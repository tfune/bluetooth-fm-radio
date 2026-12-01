idf_component_register(
    SRCS "bluetooth.c" "main.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash bt esp_ringbuf
)