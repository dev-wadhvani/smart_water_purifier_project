idf_component_register(SRCS "debug_lock.c" "debug_logic.c" INCLUDE_DIRS "include"
                       REQUIRES esp_common app_state
                       PRIV_REQUIRES board storage esp_driver_uart esp_app_format esp_system
                                     esp_timer heap log freertos)
