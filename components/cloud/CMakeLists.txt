idf_component_register(SRCS "cloud.c" "link_watch.c" "log_queue.c" "telemetry_json.c" INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES app_state storage esp_app_format esp_system esp_timer heap log freertos
                                     anedya__anedya-esp espressif__mqtt esp_event)
