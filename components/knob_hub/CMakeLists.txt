idf_component_register(
    SRCS "knob_hub.c"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        app_update
        esp_http_client
        esp-tls
        mbedtls
        esp_timer
        esp_app_format
        esp_system
)
