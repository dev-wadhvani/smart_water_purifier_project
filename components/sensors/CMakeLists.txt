idf_component_register(SRCS "sensors.c" "sensor_logic.c" INCLUDE_DIRS "include"
                       REQUIRES esp_common storage
                       PRIV_REQUIRES board app_state esp_adc esp_driver_pcnt esp_driver_gpio
                                     esp_timer log freertos)
