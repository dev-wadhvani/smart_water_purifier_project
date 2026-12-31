idf_component_register(SRCS "control.c" "control_logic.c" INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES board app_state esp_driver_gpio esp_timer esp_system freertos)
