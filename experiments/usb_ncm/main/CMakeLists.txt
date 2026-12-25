idf_component_register(SRCS "usb_ncm_main.c"
                       PRIV_REQUIRES esp_event esp_hw_support esp_netif nvs_flash freertos
                                     http_server wifi_manager awdl_research airdrop_protocol
                                     ble_manager mbedtls)
