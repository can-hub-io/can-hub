#include "platform/linux/shared/log.h"

#include <stdarg.h>
#include <stdio.h>

#include <esp_log.h>

#define LOG_TAG "can-hub"
#define LOG_LINE_SIZE 256

/* ---------- public ---------- */

void Log_Message(LogLevel level, const char *format, ...)
{
    static const esp_log_level_t levels[kLOG_LEVEL_MAX] = {
        ESP_LOG_ERROR,
        ESP_LOG_WARN,
        ESP_LOG_INFO,
        ESP_LOG_DEBUG,
    };
    char line[LOG_LINE_SIZE];
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    ESP_LOG_LEVEL(levels[level], LOG_TAG, "%s", line);
}
