set(sources "")
if(CONFIG_BRIDGE_MODE_BLE OR CONFIG_BRIDGE_MODE_COEXIST)
    set(sources "ble_manager.c")
endif()
if(CONFIG_BRIDGE_BLE_AIRDROP)
    list(APPEND sources "ble_airdrop.c")
endif()

idf_component_register(SRCS ${sources}
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES bt log)
