idf_component_register(SRCS "main.c" "grusemb.c" "memoria.c" "entradas.c" "saidas.c"
                            "clima.c" "display.c" "rede.c"
                       INCLUDE_DIRS "."
                       REQUIRES driver esp_adc esp_timer nvs_flash freertos esp_lcd
                                esp_wifi esp_netif esp_event mqtt)
