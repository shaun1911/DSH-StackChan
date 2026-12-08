/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Touch interaction helpers for the DSH terminal:
 *   - tap anywhere          -> dismiss the bubble
 *   - long press            -> replay the last spoken clip
 *   - horizontal swipe      -> cycle audio mode (normal / silent / visual-only)
 *   - approve / deny buttons-> POST the decision back to the DSH plugin
 */

#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <lvgl.h>

namespace dsh_ui {

enum class AudioMode { Normal, Silent, VisualOnly };

struct LastClip {
    std::string text;
    std::vector<int16_t> pcm;
    int rate = 16000;
    uint32_t stamp = 0;
};

/// Wire the avatar root to the gesture handlers. Caller holds the LVGL lock.
void attach(lv_obj_t* root, lv_obj_t* bubble_parent);

/// Show/hide the approve-deny buttons for a pending decision.
void show_decision(const std::string& request_id, const std::string& approve_label = "批准",
                   const std::string& deny_label = "拒绝");
void hide_decision();

void remember_clip(const LastClip& clip);
const LastClip& last_clip();
AudioMode audio_mode();
const char* audio_mode_name();

/// True while an approve/deny pair is on screen.
bool decision_pending();

/// Called on every user gesture, so the app can reset its idle timer.
using ActivitySink = void (*)();
void set_activity_sink(ActivitySink sink);

/// Set by app_dsh: receives (request_id, decision) from the buttons.
using ReplaySink = void (*)();
void set_replay_sink(ReplaySink sink);

using DecisionSink = void (*)(const std::string& request_id, bool approved);
void set_decision_sink(DecisionSink sink);

}  // namespace dsh_ui


