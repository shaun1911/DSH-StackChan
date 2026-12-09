/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "dsh_console.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>

#include <driver/usb_serial_jtag.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <driver/usb_serial_jtag.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char* _tag = "DSH-CON";

namespace {

constexpr size_t kLineMax = 256;
dsh_console::Hooks _hooks;
TaskHandle_t _task = nullptr;

void reply(const char* json)
{
    // One line, prefixed so the host can distinguish replies from logs.
    printf("## %s\n", json);
    fflush(stdout);
}

void reply_ok(const char* cmd, const char* extra)
{
    char line[320];
    if (extra != nullptr && extra[0] != '\0') {
        snprintf(line, sizeof(line), "{\"cmd\":\"%s\",\"ok\":true,%s}", cmd, extra);
    } else {
        snprintf(line, sizeof(line), "{\"cmd\":\"%s\",\"ok\":true}", cmd);
    }
    reply(line);
}

void reply_err(const char* cmd, const char* why)
{
    char line[192];
    snprintf(line, sizeof(line), "{\"cmd\":\"%s\",\"ok\":false,\"error\":\"%s\"}", cmd, why);
    reply(line);
}

int parse_int(const char* text, int fallback)
{
    if (text == nullptr || *text == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const long value = strtol(text, &end, 10);
    if (end == text) {
        return fallback;
    }
    return static_cast<int>(value);
}

void cmd_info()
{
    char extra[420] = {0};
    if (_hooks.info_extra != nullptr) {
        _hooks.info_extra(extra, sizeof(extra));
    }
    const int bright = (_hooks.brightness != nullptr) ? _hooks.brightness(-1) : -1;
    const int vol    = (_hooks.volume != nullptr) ? _hooks.volume(-1) : -1;
    char line[560];
    snprintf(line, sizeof(line),
             "{\"cmd\":\"info\",\"ok\":true,\"bright\":%d,\"vol\":%d,\"heap\":%u,\"uptime_ms\":%u%s%s}", bright, vol,
             static_cast<unsigned>(esp_get_free_heap_size()),
             static_cast<unsigned>(esp_timer_get_time() / 1000),
             (extra[0] != '\0') ? "," : "", extra);
    reply(line);
}

void handle_line(char* line)
{
    // Trim trailing CR/spaces.
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) {
        line[--n] = '\0';
    }
    while (*line == ' ' || *line == '\t') {
        ++line;
    }
    if (*line == '\0') {
        return;
    }

    char* argv[4] = {nullptr, nullptr, nullptr, nullptr};
    int argc      = 0;
    char* cursor  = line;
    while (argc < 4) {
        argv[argc++] = cursor;
        char* space  = strchr(cursor, ' ');
        if (space == nullptr) {
            break;
        }
        *space       = '\0';
        cursor       = space + 1;
        while (*cursor == ' ') {
            ++cursor;
        }
        if (*cursor == '\0') {
            break;
        }
    }

    const char* cmd = argv[0];

    if (strcmp(cmd, "help") == 0) {
        reply("{\"cmd\":\"help\",\"ok\":true,\"commands\":[\"info\",\"bright [0-100]\",\"vol [0-100]\","
              "\"wifi ap|station|status\",\"test done|decision\",\"look <yaw> <pitch>\",\"reboot\"]}");
        return;
    }
    if (strcmp(cmd, "info") == 0) {
        cmd_info();
        return;
    }
    if (strcmp(cmd, "bright") == 0) {
        if (_hooks.brightness == nullptr) {
            reply_err(cmd, "unavailable");
            return;
        }
        const int want = (argc > 1) ? parse_int(argv[1], -1) : -1;
        const int now  = _hooks.brightness(want);
        char extra[32];
        snprintf(extra, sizeof(extra), "\"bright\":%d", now);
        reply_ok(cmd, extra);
        return;
    }
    if (strcmp(cmd, "vol") == 0) {
        if (_hooks.volume == nullptr) {
            reply_err(cmd, "unavailable");
            return;
        }
        const int want = (argc > 1) ? parse_int(argv[1], -1) : -1;
        const int now  = _hooks.volume(want);
        char extra[32];
        snprintf(extra, sizeof(extra), "\"vol\":%d", now);
        reply_ok(cmd, extra);
        return;
    }
    if (strcmp(cmd, "wifi") == 0) {
        if (_hooks.wifi == nullptr) {
            reply_err(cmd, "unavailable");
            return;
        }
        char out[256] = {0};
        const char* sub = (argc > 1) ? argv[1] : "status";
        if (_hooks.wifi(sub, out, sizeof(out))) {
            reply_ok(cmd, out);
        } else {
            reply_err(cmd, "failed");
        }
        return;
    }
    if (strcmp(cmd, "test") == 0) {
        if (_hooks.notify_test == nullptr) {
            reply_err(cmd, "unavailable");
            return;
        }
        _hooks.notify_test((argc > 1) ? argv[1] : "done");
        reply_ok(cmd, "\"fired\":true");
        return;
    }
    if (strcmp(cmd, "look") == 0) {
        if (_hooks.look == nullptr) {
            reply_err(cmd, "unavailable");
            return;
        }
        _hooks.look(parse_int(argv[1], 0), parse_int(argv[2], 30));
        reply_ok(cmd, nullptr);
        return;
    }
    if (strcmp(cmd, "reboot") == 0) {
        reply_ok(cmd, "\"rebooting\":true");
        vTaskDelay(pdMS_TO_TICKS(120));
        if (_hooks.reboot != nullptr) {
            _hooks.reboot();
        } else {
            esp_restart();
        }
        return;
    }

    reply_err(cmd, "unknown command");
}

void console_task(void*)
{
    // Read straight from the USB serial/JTAG driver ring buffer. Do NOT touch the
    // VFS here: the IDF console already owns it, and re-registering it from a
    // second task panics (LoadProhibited) as soon as the first byte arrives.
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size                  = 1024;
    cfg.tx_buffer_size                  = 1024;
    const esp_err_t err                = usb_serial_jtag_driver_install(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(_tag, "usj driver: %s (assuming the console owns it)", esp_err_to_name(err));
    }

    char line[kLineMax];
    size_t len    = 0;
    uint8_t buf[64];
    for (;;) {
        const int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(60));
        if (n <= 0) {
            continue;
        }
        for (int i = 0; i < n; ++i) {
            const char ch = static_cast<char>(buf[i]);
            if (ch == '\r' || ch == '\n') {
                line[len] = '\0';
                if (len > 0) {
                    handle_line(line);
                }
                len = 0;
                continue;
            }
            if (len + 1 < sizeof(line)) {
                line[len++] = ch;
            } else {
                len = 0;  // overlong line: drop it
            }
        }
    }
}

}  // namespace

namespace dsh_console {

bool start(const Hooks& hooks)
{
    if (_task != nullptr) {
        _hooks = hooks;
        return true;
    }
    _hooks = hooks;
    if (xTaskCreate(console_task, "dsh_console", 4096, nullptr, 3, &_task) != pdPASS) {
        _task = nullptr;
        ESP_LOGE(_tag, "console task failed");
        return false;
    }
    ESP_LOGI(_tag, "serial console ready (type help)");
    return true;
}

void stop()
{
    if (_task != nullptr) {
        vTaskDelete(_task);
        _task = nullptr;
    }
}

}  // namespace dsh_console




