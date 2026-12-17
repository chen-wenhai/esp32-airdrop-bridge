idf_component_register(SRCS "wifi_manager.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES awdl_research esp_wifi esp_netif esp_event esp_timer freertos log)
