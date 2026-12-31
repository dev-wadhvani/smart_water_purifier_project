idf_component_register(SRCS "ota.c" INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES app_state storage sensors control cloud app_update esp_https_ota
                                     esp_http_client esp_app_format mbedtls esp_system esp_timer log freertos)
