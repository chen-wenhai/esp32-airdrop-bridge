idf_component_register(SRCS "airdrop_tls.c" "airdrop_http.c" "airdrop_upload.c"
                        "airdrop_chunk_stream.c" "airdrop_relay.c"
                        "airdrop_dvzip_stream.c" "airdrop_forward.c"
                        "airdrop_forward_queue.c"
                        "airdrop_bplist.c"
                        "airdrop_uti.c"
                        "airdrop_storage.c" "airdrop_download.c"
                        "r6_tls_scheduler.c" "airdrop_receiver_session.c"
                        "airdrop_sender.c" "airdrop_sender_session.c"
                       "airdrop_sender_peer.c" "airdrop_sender_tls.c"
                       "airdrop_sender_task.c" "airdrop_sender_service.c"
                        INCLUDE_DIRS "include"
                        PRIV_REQUIRES lwip mbedtls esp_timer freertos log awdl_research esp_partition
                                      ble_manager)

# Public, deliberately lab-only self-signed credential and private key.
target_add_binary_data(${COMPONENT_LIB} "certs/s3bridge_lab_cert.pem" TEXT)
target_add_binary_data(${COMPONENT_LIB} "certs/s3bridge_lab_key.pem" TEXT)
