idf_component_register(SRCS "app_main.c"
                       PRIV_REQUIRES esp_system heap nvs_flash freertos log
                                     awdl_research airdrop_protocol ble_manager wifi_manager http_server)
