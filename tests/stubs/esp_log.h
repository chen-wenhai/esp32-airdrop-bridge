#pragma once
static inline void bridge_host_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
}
#define ESP_LOGE(tag, ...) bridge_host_log((tag), __VA_ARGS__)
#define ESP_LOGW(tag, ...) bridge_host_log((tag), __VA_ARGS__)
#define ESP_LOGI(tag, ...) bridge_host_log((tag), __VA_ARGS__)
#define ESP_LOGD(tag, ...) bridge_host_log((tag), __VA_ARGS__)
