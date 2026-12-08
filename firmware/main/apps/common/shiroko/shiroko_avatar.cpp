/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * 神宫白子 avatar for StackChan.
 *
 * Frames are baked offline from the Live2D model (see tools/render_avatar_square.py):
 *   centre / look left / look right / look down / blink / ear flick / body sway L,R
 * The portrait is 240x240 on a white root, so the sides cost nothing and eight
 * poses fit in the flash the six full-width frames used.
 */

#include "shiroko_avatar.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <esp_log.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_timer.h>

#include <hal/hal.h>
#include <stackchan/stackchan.h>

#include "cbin_font.h"
#include "shiroko_frame_0.h"
#include "shiroko_frame_1.h"
#include "shiroko_frame_2.h"
#include "shiroko_frame_3.h"
#include "shiroko_frame_4.h"
#include "shiroko_frame_5.h"
#include "shiroko_frame_6.h"
#include "shiroko_frame_7.h"

static const char* _avatar_tag = "SHIROKO";

extern "C" {
extern const lv_font_t font_noto_sans_basic_16_4;
}

extern const uint8_t font_noto_sans_common_14_1_bin_start[] asm("_binary_font_noto_sans_common_14_1_bin_start");
extern const uint8_t font_noto_sans_common_14_1_bin_end[] asm("_binary_font_noto_sans_common_14_1_bin_end");

namespace shiroko {

namespace {

constexpr int kMaxSpeechBytes = 480;

/// Full-CJK font for the bubble, created once from the embedded .cbin blob.
const lv_font_t* bubble_font()
{
    static const lv_font_t* cached = nullptr;
    if (cached == nullptr) {
        cached = cbin_font_create(const_cast<uint8_t*>(font_noto_sans_common_14_1_bin_start));
        if (cached == nullptr) {
            cached = &font_noto_sans_basic_16_4;
        }
    }
    return cached;
}

/// Rounded bubble + wrapped label + close button.
class ShirokoSpeechBubble : public stackchan::avatar::SpeechBubble {
public:
    explicit ShirokoSpeechBubble(lv_obj_t* parent)
    {
        _bubble = lv_obj_create(parent);
        lv_obj_set_width(_bubble, lv_pct(88));
        lv_obj_set_height(_bubble, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(_bubble, lv_color_hex(0xF7F9FF), 0);
        lv_obj_set_style_bg_opa(_bubble, static_cast<lv_opa_t>(255 * 85 / 100), 0);
        lv_obj_set_style_border_color(_bubble, lv_color_hex(0x8FA8D8), 0);
        lv_obj_set_style_border_width(_bubble, 1, 0);
        lv_obj_set_style_radius(_bubble, 12, 0);
        lv_obj_set_style_pad_all(_bubble, 8, 0);
        lv_obj_set_style_pad_hor(_bubble, 12, 0);
        lv_obj_clear_flag(_bubble, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_align(_bubble, LV_ALIGN_BOTTOM_MID, 0, -12);
        lv_obj_add_flag(_bubble, LV_OBJ_FLAG_HIDDEN);

        _label = lv_label_create(_bubble);
        lv_obj_set_width(_label, lv_pct(100));
        lv_label_set_long_mode(_label, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_pad_right(_label, 26, 0);
        lv_obj_set_style_text_color(_label, lv_color_hex(0x1B2430), 0);
        lv_obj_set_style_text_font(_label, bubble_font(), 0);
        lv_label_set_text(_label, "");

        _close = lv_obj_create(_bubble);
        lv_obj_remove_style_all(_close);
        lv_obj_set_size(_close, 26, 26);
        lv_obj_set_style_radius(_close, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(_close, lv_color_hex(0xD5DEEC), 0);
        lv_obj_set_style_bg_opa(_close, LV_OPA_COVER, 0);
        lv_obj_align(_close, LV_ALIGN_TOP_RIGHT, 0, -6);
        lv_obj_add_flag(_close, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(_close, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(_close, on_close_clicked, LV_EVENT_CLICKED, this);

        lv_obj_t* x_label = lv_label_create(_close);
        lv_label_set_text(x_label, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_font(x_label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(x_label, lv_color_hex(0x33445C), 0);
        lv_obj_center(x_label);

        lv_obj_add_flag(_bubble, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(_bubble, on_close_clicked, LV_EVENT_CLICKED, this);
    }

    void setSpeech(std::string_view text) override
    {
        if (text.empty()) {
            clearSpeech();
            return;
        }
        const std::string clipped =
            text.size() > kMaxSpeechBytes ? std::string(text.substr(0, kMaxSpeechBytes)) : std::string(text);
        lv_label_set_text(_label, clipped.c_str());
        lv_obj_clear_flag(_bubble, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(_bubble);
    }

    void clearSpeech() override
    {
        lv_label_set_text(_label, "");
        lv_obj_add_flag(_bubble, LV_OBJ_FLAG_HIDDEN);
    }

    void setTextFont(void* font) override
    {
        if (font != nullptr) {
            lv_obj_set_style_text_font(_label, static_cast<const lv_font_t*>(font), 0);
        }
    }

private:
    static void on_close_clicked(lv_event_t* event)
    {
        auto* self = static_cast<ShirokoSpeechBubble*>(lv_event_get_user_data(event));
        if (self != nullptr) {
            self->clearSpeech();
        }
    }

    lv_obj_t* _bubble = nullptr;
    lv_obj_t* _label  = nullptr;
    lv_obj_t* _close  = nullptr;
};

constexpr int kCentre    = 0;
constexpr int kLookLeft  = 1;
constexpr int kLookRight = 2;
constexpr int kLookDown  = 3;
constexpr int kBlink     = 4;
constexpr int kEar       = 5;
constexpr int kSwayLeft  = 6;
constexpr int kSwayRight = 7;

const lv_image_dsc_t* const kFrames[] = {
    &shiroko_frame_0, &shiroko_frame_1, &shiroko_frame_2, &shiroko_frame_3,
    &shiroko_frame_4, &shiroko_frame_5, &shiroko_frame_6, &shiroko_frame_7,
};

/// Body sway cycle: centre -> lean left -> centre -> lean right.
constexpr int kSwayCycle[] = {kCentre, kSwayLeft, kCentre, kSwayRight};

bool is_look_pose(int pose)
{
    return pose == kLookLeft || pose == kLookRight || pose == kLookDown;
}

bool is_settled_pose(int pose)
{
    return !is_look_pose(pose);
}

}  // namespace

const lv_font_t* cjk_font()
{
    return bubble_font();
}

void ShirokoAvatar::init(lv_obj_t* parent)
{
    _root = lv_obj_create(parent);
    lv_obj_remove_style_all(_root);
    lv_obj_set_size(_root, lv_pct(100), lv_pct(100));
    // Not clickable: taps must fall through to the app screen handler, which is
    // what wakes the screensaver and dismisses the bubble.
    lv_obj_clear_flag(_root, LV_OBJ_FLAG_CLICKABLE);
    // Black backdrop: matches the baked frames and the 40 px side margins.
    lv_obj_set_style_bg_color(_root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(_root, LV_OPA_COVER, 0);
    lv_obj_clear_flag(_root, LV_OBJ_FLAG_SCROLLABLE);

    _image = lv_image_create(_root);
    lv_image_set_src(_image, kFrames[kCentre]);
    lv_obj_set_size(_image, 240, 240);
    lv_obj_center(_image);

    // Screensaver veil: a real dim layer, because the panel backlight alone is
    // far too subtle on a white background.
    _scrim = lv_obj_create(_root);
    lv_obj_remove_style_all(_scrim);
    lv_obj_set_size(_scrim, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(_scrim, lv_color_hex(0x0B1018), 0);
    lv_obj_set_style_bg_opa(_scrim, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(_scrim, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(_scrim, LV_OBJ_FLAG_HIDDEN);

    _zzz = lv_label_create(_root);
    lv_label_set_text(_zzz, "Z z z");
    lv_obj_set_style_text_font(_zzz, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(_zzz, lv_color_hex(0xA9BEE4), 0);
    lv_obj_align(_zzz, LV_ALIGN_TOP_RIGHT, -14, 54);
    lv_obj_add_flag(_zzz, LV_OBJ_FLAG_HIDDEN);

    _key_elements.speechBubble = std::make_unique<ShirokoSpeechBubble>(_root);
}

void ShirokoAvatar::start_pose(int index, bool slide)
{
    if (index == _pose || _pending_pose >= 0) {
        return;
    }
    if (!slide) {
        // Sway is a body movement, not a turn: switch in place.
        _pose  = index;
        _frame = index;
        lv_image_set_src(_image, kFrames[index]);
        lv_obj_set_size(_image, 240, 240);
        return;
    }
    _pending_pose = index;
    _swing_step   = 0;
    _swing_dir    = (index == kLookLeft) ? -1 : (index == kLookRight ? 1 : 0);
}

void ShirokoAvatar::update()
{
    if (_paused) {
        return;
    }

    Avatar::update();

    if (_image == nullptr) {
        return;
    }

    const uint32_t now = GetHAL().millis();

    if (now - _last_tick < 66) {
        return;
    }
    _last_tick = now;

    // 1 px bob, plus a 1 px sideways drift so the whole body reads as breathing.
    constexpr float kTwoPi = 6.2831853f;
    const float period     = _calm ? 9.5f : 6.5f;
    const int dy           = static_cast<int>(sinf((now / 1000.0f) * kTwoPi / period));

    // Turn in progress: slide toward the direction, swap at the midpoint, slide back.
    if (_pending_pose >= 0) {
        static const int kOut[] = {0, 4, 8, 8, 4, 0};
        if (_swing_step == 3) {
            _pose  = _pending_pose;
            _frame = _pose;
            lv_image_set_src(_image, kFrames[_pose]);
            lv_obj_set_size(_image, 240, 240);
        }
        lv_obj_align(_image, LV_ALIGN_CENTER, _swing_dir * kOut[_swing_step], dy);
        ++_swing_step;
        if (_swing_step > 5) {
            _pending_pose = -1;
            _swing_step   = 0;
            lv_obj_align(_image, LV_ALIGN_CENTER, 0, dy);
        }
        return;
    }

    // Bob only invalidates the 240x240 image area when the offset changes, so
    // skip the align call (and its redraw) while dy stays put.
    if (dy != _last_dy) {
        _last_dy = dy;
        lv_obj_align(_image, LV_ALIGN_CENTER, 0, dy);
    }

    // Body sway: the idle baseline, every 1.8-2.8 s (slower while asleep).
    if (is_settled_pose(_pose) && now >= _next_sway) {
        _sway_index = (_sway_index + 1) % 4;
        start_pose(kSwayCycle[_sway_index], false);
        const uint32_t gap = _calm ? 3200 : 1800;
        _next_sway         = now + gap + (esp_random() % gap);
    }

    // Look-around on top of the sway, head and body turning together.
    if (is_settled_pose(_pose) && now >= _next_pose) {
        start_pose(kLookLeft + static_cast<int>(esp_random() % 3), true);
        _pose_until = now + 1400 + (esp_random() % 1200);
    } else if (is_look_pose(_pose) && now >= _pose_until) {
        start_pose(kCentre, true);
        const uint32_t gap = _calm ? 9000 : 4000;
        _next_pose         = now + gap + (esp_random() % gap);
    }

    // Blink / ear flick only when not mid-turn.
    if (is_settled_pose(_pose)) {
        if (now >= _next_blink) {
            _blink_until = now + 170;
            _next_blink  = now + 2600 + (esp_random() % 2600);
        } else if (now >= _next_ear) {
            _ear_until = now + 300;
            _next_ear  = now + 6000 + (esp_random() % 5000);
        }
    }

    if (_calm && _zzz != nullptr) {
        static int last_zdy = 99;
        const int zdy = static_cast<int>(sinf((now / 1000.0f) * kTwoPi / 5.0f) * 3.0f);
        if (zdy != last_zdy) {
            last_zdy = zdy;
            lv_obj_align(_zzz, LV_ALIGN_TOP_RIGHT, -14, 54 + zdy);
        }
    }

    int frame = _pose;
    if (now < _blink_until) {
        frame = kBlink;
    } else if (now < _ear_until) {
        frame = kEar;
    }
    if (frame != _frame) {
        _frame = frame;
        lv_image_set_src(_image, kFrames[frame]);
        lv_obj_set_size(_image, 240, 240);
    }

    static uint32_t s_frames       = 0;
    static uint32_t s_window_start = 0;
    ++s_frames;
    if (s_window_start == 0) {
        s_window_start = now;
    } else if (now - s_window_start >= 5000) {
        const float fps = s_frames * 1000.0f / static_cast<float>(now - s_window_start);
        ESP_LOGI(_avatar_tag, "fps=%.1f heap=%u", fps, static_cast<unsigned>(esp_get_free_heap_size()));
        s_frames       = 0;
        s_window_start = now;
    }
}

void ShirokoAvatar::set_calm(bool calm)
{
    _calm = calm;
    if (_scrim != nullptr) {
        if (calm) {
            lv_obj_clear_flag(_scrim, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_opa(_scrim, static_cast<lv_opa_t>(255 * 55 / 100), 0);
            lv_obj_move_foreground(_scrim);
        } else {
            lv_obj_add_flag(_scrim, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (_zzz != nullptr) {
        if (calm) {
            lv_obj_clear_flag(_zzz, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(_zzz);
        } else {
            lv_obj_add_flag(_zzz, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void ShirokoAvatar::set_paused(bool paused)
{
    _paused = paused;
}

void ShirokoAvatar::debug_info(char* out, size_t len) const
{
    const void* src = (_image != nullptr) ? lv_image_get_src(_image) : nullptr;
    lv_image_header_t hdr = {};
    lv_result_t res = LV_RESULT_INVALID;
    if (src != nullptr) {
        res = lv_image_decoder_get_info(src, &hdr);
    }
    const void* data_ptr = nullptr;
    unsigned b0 = 0;
    if (src != nullptr) {
        data_ptr = reinterpret_cast<const lv_image_dsc_t*>(src)->data;
        if (data_ptr != nullptr) {
            b0 = static_cast<const uint8_t*>(data_ptr)[0];
        }
    }
    snprintf(out, len,
             "frame=%d pose=%d pending=%d paused=%d src=%p dec=%d magic=0x%02x cf=%d %ux%u box=%dx%d b0=%02x",
             _frame, _pose, _pending_pose, static_cast<int>(_paused), src,
             static_cast<int>(res == LV_RESULT_OK), hdr.magic, static_cast<int>(hdr.cf), hdr.w, hdr.h,
             _image != nullptr ? static_cast<int>(lv_obj_get_width(_image)) : -1,
             _image != nullptr ? static_cast<int>(lv_obj_get_height(_image)) : -1, b0);
}

}  // namespace shiroko




