idf_component_register(SRCS "main.c" "grusemb.c"
                       INCLUDE_DIRS "."
                       REQUIRES driver esp_adc esp_timer nvs_flash freertos esp_lcd)
