#pragma once

#include <stddef.h>
#include <stdint.h>

// Extended AirDrop mDNS answer modeled on ESP32Drop's validated record set
// (0BSD): _airdrop PTR/SRV/TXT/AAAA + NSEC(host,instance) + the two modern
// pairing services. TXT flags=1019 (0x3FB), all records in the answer section.
size_t airdrop_advert_ext_build(uint8_t *packet, size_t capacity,
                                const char *service_id, const char *host_name,
                                uint16_t port, const uint8_t ipv6[16]);
