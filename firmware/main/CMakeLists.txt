idf_component_register(
    SRCS
        "oled.c"
        "encoders.c"
        "audio.c"
        "fm.c"
        "bluetooth.c"
        "main.c"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        bt
        esp_ringbuf
        esp_driver_i2s
        esp_driver_gpio
        esp_driver_i2c
        esp_timer
)
