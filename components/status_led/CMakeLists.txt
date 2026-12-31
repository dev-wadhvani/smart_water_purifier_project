idf_component_register(SRCS "status_led.c" "led_logic.c" INCLUDE_DIRS "include"
                       REQUIRES app_state esp_common
                       PRIV_REQUIRES board espressif__led_strip esp_timer log freertos)
