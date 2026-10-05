#pragma once

#include <stdarg.h>

static inline void nest_host_log_discard(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
}

#define esp_err_to_name(error) ((void)(error), "host-error")
#define ESP_LOGD(...) nest_host_log_discard(__VA_ARGS__)
#define ESP_LOGI(...) nest_host_log_discard(__VA_ARGS__)
#define ESP_LOGW(...) nest_host_log_discard(__VA_ARGS__)
#define ESP_LOGE(...) nest_host_log_discard(__VA_ARGS__)
