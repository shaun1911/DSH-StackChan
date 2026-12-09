/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * USB serial control channel. The device has no on-screen settings any more, so
 * the desktop tool (tools/dsh-admin) talks to it over the same USB-CDC port that
 * carries the logs.
 *
 * Protocol: one command per line ("\n" or "\r\n"), replies are single lines
 * starting with "## " and carrying a JSON object, so the host can filter them
 * out of the log stream trivially:
 *
 *   host: info
 *   dev : ## {"cmd":"info","ok":true,...}
 */
#pragma once
#include <cstddef>
#include <cstdint>

namespace dsh_console {

/// Everything the console needs from the app. Any of them may be null.
struct Hooks {
    /// -1 = query, 0..100 = set. Returns the resulting level.
    int (*brightness)(int level)                                = nullptr;
    /// -1 = query, 0..100 = set. Returns the resulting level.
    int (*volume)(int level)                                    = nullptr;
    /// "ap" | "station" | "status" | "forget".
    bool (*wifi)(const char* sub, char* out, size_t len)        = nullptr;
    /// Fire a sample notification ("done" | "decision") for wiring tests.
    void (*notify_test)(const char* kind)                       = nullptr;
    /// Extra device facts appended to `info` (already-formatted JSON members).
    void (*info_extra)(char* out, size_t len)                   = nullptr;
    /// Reboot the device.
    void (*reboot)()                                            = nullptr;
    /// Calibration: absolute head pose, degrees.
    void (*look)(int yaw, int pitch)                            = nullptr;
};

bool start(const Hooks& hooks);
void stop();

}  // namespace dsh_console
