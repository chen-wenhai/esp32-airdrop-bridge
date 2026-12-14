idf_component_register(SRCS "awdl_action.c" "awdl_frame.c" "awdl_probe.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_timer freertos log)
