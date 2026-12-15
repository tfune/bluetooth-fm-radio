#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include "oled.h"
#include "esp_check.h"

enum { WIDTH = 128, HEIGHT = 64, PAGES = HEIGHT / 8 };
static const char *TAG = "OLED";
static i2c_master_dev_handle_t display;
static uint8_t frame[PAGES][WIDTH + 1]; // First byte of each page is the I2C control byte.

static void pixel(unsigned x, unsigned y) {
    if (x < WIDTH && y < HEIGHT) frame[y / 8][1 + x] |= 1U << (y % 8);
}

// Five columns per glyph, least significant bit at the top.
static const uint8_t font['_' + 1][5] = {
    ['G']={62,65,73,73,58}, ['J']={32,64,65,63,1}, ['K']={127,8,20,34,65},
    ['P']={127,9,9,9,6}, ['Q']={62,65,81,33,94}, ['S']={38,73,73,73,50},
    ['W']={63,64,56,64,63}, ['X']={99,20,8,20,99}, ['Y']={7,8,112,8,7},
    ['!']={0,0,95,0,0}, ['"']={0,7,0,7,0}, ['#']={20,127,20,127,20},
    ['$']={36,42,127,42,18}, ['%']={99,19,8,100,99}, ['&']={54,73,85,34,80},
    [39]={0,0,7,0,0}, ['(']={0,28,34,65,0}, [')']={0,65,34,28,0},
    ['*']={20,8,62,8,20}, ['+']={8,8,62,8,8}, [',']={0,80,48,0,0},
    ['-']={8,8,8,8,8}, ['/']={32,16,8,4,2}, [':']={0,54,54,0,0},
    [';']={0,86,54,0,0}, ['<']={8,20,34,65,0}, ['=']={20,20,20,20,20},
    ['>']={0,65,34,20,8}, ['?']={2,1,81,9,6}, ['@']={62,65,93,85,30},
    ['[']={0,127,65,65,0}, [92]={2,4,8,16,32}, [']']={0,65,65,127,0},
    ['^']={4,2,1,2,4}, ['_']={64,64,64,64,64},
    ['0']={62,65,65,65,62}, ['1']={0,66,127,64,0}, ['2']={98,81,73,73,70},
    ['3']={34,65,73,73,54}, ['4']={24,20,18,127,16}, ['5']={39,69,69,69,57},
    ['6']={62,73,73,73,50}, ['7']={1,113,9,5,3}, ['8']={54,73,73,73,54},
    ['9']={38,73,73,73,62}, ['.']={0,96,96,0,0},
    ['A']={126,9,9,9,126}, ['B']={127,73,73,73,54}, ['C']={62,65,65,65,34},
    ['D']={127,65,65,34,28}, ['E']={127,73,73,73,65}, ['F']={127,9,9,9,1},
    ['H']={127,8,8,8,127}, ['I']={0,65,127,65,0}, ['L']={127,64,64,64,64},
    ['M']={127,2,12,2,127}, ['N']={127,4,8,16,127}, ['O']={62,65,65,65,62},
    ['R']={127,9,25,41,70}, ['T']={1,1,127,1,1}, ['U']={63,64,64,64,63},
    ['V']={31,32,64,32,31}, ['Z']={97,81,73,69,67},
};

static void text_at(int x, int y, int scale, const char *s) {
    for (; *s; ++s, x += 6 * scale) {
        unsigned ch = (unsigned char)*s;
        if (ch > '_') continue;
        for (int i = 0; i < 5 * scale; ++i) {
            for (int j = 0; j < 7 * scale; ++j) {
                if (font[ch][i / scale] & (1U << (j / scale))) pixel(x+i, y+j);
            }
        }
    }
}

static void bluetooth_symbol(int center, int radius) {
    int extent = radius * 2;
    for (int y = -extent; y <= extent; ++y) {
        for (int x = 62; x <= 64; ++x) pixel(x, center + y);
    }
    for (int side = -1; side <= 1; side += 2) {
        for (int offset = -1; offset <= 1; ++offset) {
            for (int i = -radius; i <= radius; ++i) {
                pixel(63 + i + offset, center + side * i);
            }
            for (int i = 0; i <= radius; ++i) {
                pixel(63 + i + offset, center + side * (extent - i));
            }
        }
    }
}

// Convert each UTF-8 sequence to a single display cell. The panel font is uppercase.
enum { FIELD_SIZE = sizeof(((radio_track_t *)0)->title), CAPACITY = WIDTH / 6 };

static int normalize(const char *src, char cells[FIELD_SIZE]) {
    int len = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && len < FIELD_SIZE - 1) {
        unsigned c = *s++;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c >= 128) {
            bool punctuation = c == 0xe2 && s[0] == 0x80;
            unsigned tail = punctuation ? s[1] : 0;
            c = tail == 0x98 || tail == 0x99 ? 39 :
                tail == 0x93 || tail == 0x94 ? '-' : '?';
            while ((*s & 0xc0) == 0x80) ++s;
        }
        if (c < 32) c = ' ';
        if (c == ' ' && (!len || cells[len-1] == ' ')) continue;
        cells[len++] = c > '_' ? '?' : (char)c;
    }
    while (len && cells[len-1] == ' ') --len;
    cells[len] = 0;
    return len;
}

static void caption(const char *s) {
    text_at((WIDTH - (6 * (int)strlen(s) - 1)) / 2, 40, 1, s);
}

// Four seconds per field, extended to allow a complete scroll with end holds.
static int duration(int len) {
    if (!len) return 0;
    int ticks = len - CAPACITY + 9;
    return ticks < 16 ? 16 : ticks;
}

static void track_caption(const radio_track_t *track, int64_t elapsed) {
    char title[FIELD_SIZE], artist[FIELD_SIZE];
    int t = normalize(track->title, title);
    int a = normalize(track->artist, artist);
    if (!t && !a) {
        caption("CONNECTED");
        return;
    }
    int tick = (elapsed / 250000) % (duration(t) + duration(a));
    bool show_title = tick < duration(t);
    if (!show_title) tick -= duration(t);
    char *line = show_title ? title : artist;
    int travel = (show_title ? t : a) - CAPACITY;
    if (travel > 0) {
        int offset = tick <= 4 ? 0 : tick >= travel + 4 ? travel : tick - 4;
        line += offset;
        line[CAPACITY] = 0;
    }
    caption(line);
}

static void draw(bool fm, int frequency, bool connected, int volume,
                 const radio_track_t *track, int64_t elapsed) {
    memset(frame, 0, sizeof(frame));
    char value[16];
    if (fm) {
        snprintf(value, sizeof(value), "%d.%d", frequency / 10, frequency % 10);
        int width = 18 * (int)strlen(value) - 3;
        int left = (WIDTH - width - 23) / 2;
        text_at(left, 7, 3, value);
        text_at(left + width + 6, 7, 1, "FM");
        text_at(left + width + 6, 21, 1, "MHZ");
        caption("FM RADIO");
    } else {
        bluetooth_symbol(17, 8);
        if (connected) track_caption(track, elapsed);
        else caption("NO DEVICE");
    }

    text_at(4, 53, 1, volume ? "VOL" : "MUTE");
    for (int i = 0; i < 15; ++i) {
        for (int x = 0; x < 4; ++x) {
            for (int y = i < volume ? 52 : 59; y <= 59; ++y) pixel(31 + 5*i + x, y);
        }
    }
    snprintf(value, sizeof(value), "%02d", volume);
    text_at(113, 53, 1, value);
}

static esp_err_t send(const uint8_t *bytes, size_t length) {
    return i2c_master_transmit(display, bytes, length, 50);
}

esp_err_t oled_init(i2c_master_bus_handle_t bus) {
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x3c,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &config, &display), TAG, "Attach");
    // SSD1309 command table, 128x64 glass. No separate reset GPIO on this board.
    static const uint8_t init[] = {
        0x00, 0xae, 0x2e,       // Commands, display off, scroll off
        0xd5, 0xa0, 0xa8, 0x3f, // Clock and 64-row multiplex
        0xd3, 0x00, 0x40,       // Offset and start line
        0x20, 0x02, 0xa1, 0xc8, // Page addressing, segment and COM orientation
        0xda, 0x12, 0x81, 0x6f, // Alternate COM pins, moderate contrast
        0xd9, 0xd3, 0xdb, 0x20, // Precharge and VCOMH
        0xa4, 0xa6,             // Display RAM, normal polarity
    };
    return send(init, sizeof(init));
}

// Application task only. Keep the panel off until the first full frame is written.
esp_err_t oled_update(bool fm, int frequency, bool connected, int volume,
                      const radio_track_t *track) {
    static uint8_t previous[PAGES][WIDTH + 1];
    static radio_track_t last;
    static int64_t start;
    static bool first = true;
    int64_t now = esp_timer_get_time();
    static int last_station = -1;
    int station = fm ? frequency : 0;
    if (station != last_station || (!fm && !connected) || strcmp(track->title, last.title) ||
        strcmp(track->artist, last.artist)) {
        start = now;
        last_station = station;
        last = *track;
    }
    draw(fm, frequency, connected, volume, track, now - start);
    for (int p = 0; p < PAGES; ++p) {
        frame[p][0] = 0x40;
        if (!first && !memcmp(previous[p], frame[p], sizeof(frame[p]))) continue;
        const uint8_t address[] = {0x00, 0xb0 | p, 0x00, 0x10};
        ESP_RETURN_ON_ERROR(send(address, sizeof(address)), TAG, "Page %d address", p);
        ESP_RETURN_ON_ERROR(send(frame[p], sizeof(frame[p])), TAG, "Page %d data", p);
        memcpy(previous[p], frame[p], sizeof(frame[p]));
    }
    if (first) {
        const uint8_t on[] = {0x00, 0xaf};
        ESP_RETURN_ON_ERROR(send(on, sizeof(on)), TAG, "Panel on");
    }
    first = false;
    return ESP_OK;
}
