idf_component_register(SRCS "http_server.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES esp_http_server esp_system airdrop_protocol
                       EMBED_TXTFILES "status.html")
