idf_component_register(SRCS "net.c" INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES app_state storage sensors esp_wifi esp_netif esp_event esp_timer
                                     esp_system log freertos espressif__network_provisioning protocomm)
