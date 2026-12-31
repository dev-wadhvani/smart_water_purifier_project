set(C ../../../components)
idf_component_register(
    SRCS test_main.c
         ${C}/app_state/app_state.c ${C}/control/control_logic.c ${C}/sensors/sensor_logic.c
         ${C}/debug_lock/debug_logic.c ${C}/status_led/led_logic.c ${C}/cloud/link_watch.c ${C}/cloud/log_queue.c ${C}/cloud/telemetry_json.c
         ${C}/storage/storage.c
    INCLUDE_DIRS ${C}/app_state/include ${C}/control/include ${C}/sensors/include
                 ${C}/debug_lock/include ${C}/status_led/include ${C}/cloud/include ${C}/storage/include
    PRIV_REQUIRES nvs_flash log freertos)
