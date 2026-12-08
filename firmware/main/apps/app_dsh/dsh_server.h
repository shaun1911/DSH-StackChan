/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * LAN listener for DSH notifications.
 *
 *   GET  /health           -> {"ok":true,"rate":<codec rate>,"ip":"..."}
 *   POST /notify  (JSON)   -> {"kind":"task_done|need_decision|info",
 *                              "title":"...","text":"...",
 *                              "tone":true,
 *                              "pcm_b64":"...","pcm_rate":16000}
 *
 * Bodies up to 512 KiB are buffered in PSRAM; the codec is fed straight from
 * that buffer, so a 10 s clip does not touch internal RAM.
 */

#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace dsh {

struct Notification {
    std::string kind;
    std::string title;
    std::string text;
    std::string request_id;   // approval id, when kind == need_decision
    bool tone = true;
    std::vector<int16_t> pcm;
    int pcm_rate = 16000;
};

using NotifyHandler = std::function<void(const Notification&)>;

/// Bind `port` and serve until server_stop(). `handler` runs on the HTTP task.
bool server_start(int port, NotifyHandler handler);

/// IPv4 of the last client that posted a notification ("" when unknown).
const char* last_client_ip();
void server_stop();

}  // namespace dsh

