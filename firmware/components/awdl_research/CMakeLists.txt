idf_component_register(SRCS "airdrop_advert.c" "airdrop_advert_ext.c" "awdl_action.c" "awdl_cadence.c" "awdl_data.c" "awdl_echo.c"
                       "awdl_frame.c" "awdl_link.c" "awdl_netif.c" "awdl_probe.c"
                       "awdl_tcp_meta.c" "awdl_tls_trace.c" "awdl_txseq.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_timer freertos log esp_hw_support
                                     esp_netif lwip)
