/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "dsh_ui.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <stackchan/stackchan.h>
#include <apps/common/shiroko/shiroko_avatar.h>

static const char* _tag = "DSH-UI";

namespace dsh_ui {
namespace {

LastClip _clip;
AudioMode _mode = AudioMode::Normal;
DecisionSink _sink = nullptr;
ReplaySink _replay = nullptr;
ActivitySink _activity = nullptr;

lv_obj_t* _root = nullptr;
lv_obj_t* _btn_row = nullptr;
lv_obj_t* _btn_approve = nullptr;
lv_obj_t* _btn_deny = nullptr;
std::string _request_id;

uint32_t now_ms()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

void hide_bubble()
{
    // The avatar owns the bubble; tapping anywhere just clears it.
    if (::GetStackChan().hasAvatar()) {
        ::GetStackChan().avatar().clearSpeech();
    }
}

void cycle_mode()
{
    switch (_mode) {
        case AudioMode::Normal:
            _mode = AudioMode::Silent;
            break;
        case AudioMode::Silent:
            _mode = AudioMode::VisualOnly;
            break;
        default:
            _mode = AudioMode::Normal;
            break;
    }
    ESP_LOGI(_tag, "audio mode -> %s", audio_mode_name());
}

void on_root_event(lv_event_t* event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    ESP_LOGI(_tag, "screen event code=%d", static_cast<int>(code));
    if (_activity != nullptr) {
        _activity();
    }
    if (code == LV_EVENT_GESTURE) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) {
            cycle_mode();
        }
        return;
    }
    if (code == LV_EVENT_LONG_PRESSED) {
        ESP_LOGI(_tag, "replay last clip (%u samples)", static_cast<unsigned>(_clip.pcm.size()));
        if (_replay != nullptr) {
            _replay();
        }
        return;
    }
    if (code == LV_EVENT_CLICKED) {
        hide_bubble();
    }
}

void on_approve(lv_event_t*)
{
    if (_sink && !_request_id.empty()) {
        _sink(_request_id, true);
    }
    hide_decision();
    hide_bubble();
}

void on_deny(lv_event_t*)
{
    if (_sink && !_request_id.empty()) {
        _sink(_request_id, false);
    }
    hide_decision();
    hide_bubble();
}

lv_obj_t* make_button(lv_obj_t* parent, const char* text, lv_color_t color, lv_event_cb_t cb)
{
    lv_obj_t* btn = lv_obj_create(parent);
    lv_obj_set_size(btn, 120, 44);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(btn, 12, 0);
    lv_obj_set_style_shadow_opa(btn, LV_OPA_40, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, shiroko::cjk_font(), 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);
    return btn;
}

}  // namespace

void attach(lv_obj_t* root, lv_obj_t* bubble_parent)
{
    _root = root;
    lv_obj_add_flag(_root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(_root, on_root_event, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(_root, on_root_event, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(_root, on_root_event, LV_EVENT_GESTURE, nullptr);

    _btn_row = lv_obj_create(bubble_parent);
    lv_obj_remove_style_all(_btn_row);
    lv_obj_set_size(_btn_row, lv_pct(92), 52);
    lv_obj_set_flex_flow(_btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(_btn_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    // Top strip: the speech bubble already owns the bottom of the screen.
    lv_obj_align(_btn_row, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_add_flag(_btn_row, LV_OBJ_FLAG_HIDDEN);

    _btn_approve = make_button(_btn_row, "批准", lv_color_hex(0x2E7D32), on_approve);
    _btn_deny    = make_button(_btn_row, "拒绝", lv_color_hex(0xB03A2E), on_deny);
    (void)_btn_approve;
    (void)_btn_deny;
}

void show_decision(const std::string& request_id, const std::string&, const std::string&)
{
    _request_id = request_id;
    if (_btn_row != nullptr) {
        lv_obj_clear_flag(_btn_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(_btn_row);
    }
}

void hide_decision()
{
    _request_id.clear();
    if (_btn_row != nullptr) {
        lv_obj_add_flag(_btn_row, LV_OBJ_FLAG_HIDDEN);
    }
}

void remember_clip(const LastClip& clip)
{
    _clip.text  = clip.text;
    _clip.pcm   = clip.pcm;
    _clip.rate  = clip.rate;
    _clip.stamp = now_ms();
}

const LastClip& last_clip()
{
    return _clip;
}

bool decision_pending()
{
    return !_request_id.empty();
}

void set_activity_sink(ActivitySink sink)
{
    _activity = sink;
}

AudioMode audio_mode()
{
    return _mode;
}

const char* audio_mode_name()
{
    switch (_mode) {
        case AudioMode::Silent:
            return "silent";
        case AudioMode::VisualOnly:
            return "visual";
        default:
            return "normal";
    }
}

void set_decision_sink(DecisionSink sink)
{
    _sink = sink;
}

void set_replay_sink(ReplaySink sink)
{
    _replay = sink;
}

}  // namespace dsh_ui






