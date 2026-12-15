#include "encoders.h"
#include "radio_pins.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

enum { SAMPLE_US = 500, DEBOUNCE_US = 25000, EDGES_PER_CLICK = 4 };

static const struct {
    const char *name;
    gpio_num_t clk, dt, sw;
} pins[KNOBS] = {
    [VOL] = {"VOL", RADIO_VOL_CLK, RADIO_VOL_DT, RADIO_VOL_SW},
    [TUNE] = {"TUNE", RADIO_TUNE_CLK, RADIO_TUNE_DT, RADIO_TUNE_SW},
};

typedef struct {
    int previous, edges;
    bool candidate, pressed;
    int64_t changed;
} decoder_t;

static action_t rotate(decoder_t *d, int ab) {
    // CLK is the high bit. Reversing a bouncing edge cancels its contribution.
    static const int8_t delta[] = {
         0, -1,  1,  0,
         1,  0,  0, -1,
        -1,  0,  0,  1,
         0,  1, -1,  0
    };
    int old = d->previous;
    d->previous = ab;
    if ((old ^ ab) == 3) {
        d->edges = 0; // Both lines changed between samples. Direction unknown.
        return NONE;
    }
    d->edges += delta[old * 4 + ab];
    if (d->edges > -EDGES_PER_CLICK && d->edges < EDGES_PER_CLICK) return NONE;
    action_t action = d->edges > 0 ? UP : DOWN;
    d->edges = 0;
    return action;
}

static action_t button(decoder_t *d, bool low, int64_t now) {
    if (low != d->candidate) {
        d->candidate = low;
        d->changed = now;
    }
    if (low == d->pressed || now - d->changed < DEBOUNCE_US) return NONE;
    d->pressed = low;
    return low ? PRESS : RELEASE;
}

typedef struct {
    int knob;
    action_t action;
    unsigned lost;
} event_t;

static decoder_t states[KNOBS];
static QueueHandle_t events;

static int read_ab(int k) {
    return (gpio_get_level(pins[k].clk) << 1) | gpio_get_level(pins[k].dt);
}

static void post(int k, action_t action) {
    static unsigned lost;
    if (action == NONE) return;
    event_t event = {k, action, lost};
    if (xQueueSend(events, &event, 0) != pdTRUE) ++lost;
}

// ESP_TIMER_TASK callback. Keep UART and all application work off the timer task.
static void sample(void *arg) {
    (void)arg;
    int64_t now = esp_timer_get_time();
    for (int k = 0; k < KNOBS; ++k) {
        post(k, rotate(&states[k], read_ab(k)));
        post(k, button(&states[k], !gpio_get_level(pins[k].sw), now));
    }
}

esp_err_t encoders_start(void) {
    gpio_config_t inputs = { .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_DISABLE };
    for (int k = 0; k < KNOBS; ++k) {
        inputs.pin_bit_mask |= (1ULL << pins[k].clk) | (1ULL << pins[k].dt) |
                               (1ULL << pins[k].sw);
    }
    // External pull-ups only, including input-only GPIO34/35.
    esp_err_t ret = gpio_config(&inputs);
    if (ret != ESP_OK) return ret;
    for (int k = 0; k < KNOBS; ++k) {
        states[k].previous = read_ab(k);
        states[k].pressed = states[k].candidate = !gpio_get_level(pins[k].sw);
    }
    events = xQueueCreate(32, sizeof(event_t));
    if (!events) return ESP_ERR_NO_MEM;
    esp_timer_handle_t timer = NULL;
    const esp_timer_create_args_t args = {
        .callback = sample, .name = "encoders", .skip_unhandled_events = true
    };
    ret = esp_timer_create(&args, &timer);
    if (ret == ESP_OK) ret = esp_timer_start_periodic(timer, SAMPLE_US);
    if (ret != ESP_OK) {
        if (timer) esp_timer_delete(timer);
        vQueueDelete(events);
        return ret;
    }

    ESP_LOGI("ENC", "Controls ready");
    return ESP_OK;
}

void encoders_poll(encoder_handler_t handle) {
    event_t event, next;
    static unsigned lost;
    if (xQueueReceive(events, &event, pdMS_TO_TICKS(100)) != pdTRUE) return;
    if (event.lost != lost) {
        lost = event.lost;
        ESP_LOGW("ENC", "Lost events: %u", lost);
    }
    int steps = 0;
    if (event.action == UP || event.action == DOWN) {
        steps = event.action;
        // Combine queued turns without crossing a reversal or button event.
        while (xQueuePeek(events, &next, 0) == pdTRUE &&
               next.knob == event.knob && next.action == event.action &&
               next.lost == lost && steps < 100 && steps > -100) {
            xQueueReceive(events, &next, 0);
            steps += next.action;
        }
    }
    ESP_LOGD("ENC", "%s action=%d steps=%d", pins[event.knob].name, event.action, steps);
    handle(event.knob, event.action, steps);
}
