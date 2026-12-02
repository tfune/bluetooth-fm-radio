idf_component_register(
    SRCS "audio.c" "bluetooth.c" "main.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash bt esp_ringbuf esp_driver_i2s
)