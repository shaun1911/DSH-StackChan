/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * 神宫白子 avatar for StackChan: baked frames from the Live2D model, a speech
 * bubble with a close button, and idle motion that turns head AND body (like
 * Live2D's mouse tracking) without any runtime scaling.
 */

#pragma once
#include <cstddef>
#include <cstdint>

#include <lvgl.h>
#include <stackchan/avatar/avatar.h>

namespace shiroko {

/// Full-CJK LVGL font used by the bubble and by any app-side label.
const lv_font_t* cjk_font();

class ShirokoAvatar : public stackchan::avatar::Avatar {
public:
    /// Build the portrait + bubble. Caller holds the LVGL lock.
    void init(lv_obj_t* parent);

    /// Idle motion, called by the framework ~14 times per second.
    void update() override;

    /// Screensaver: calmer bob, much rarer look-around.
    void set_calm(bool calm);

    /// Freeze rendering while audio plays.
    void set_paused(bool paused);

    /// Diagnostics for the /state endpoint.
    void debug_info(char* out, size_t len) const;

private:
    void start_pose(int index, bool slide);

    lv_obj_t* _root     = nullptr;
    lv_obj_t* _image    = nullptr;
    lv_obj_t* _scrim    = nullptr;   // dark veil while the screensaver is on
    lv_obj_t* _zzz      = nullptr;   // "Z z z" marker
    uint32_t _last_tick = 0;
    int _frame          = -1;   // frame currently on screen
    int _last_dy        = 99;   // last applied vertical bob offset
    int _pose           = 0;    // pose we are settled on (0 = centre)
    int _pending_pose   = -1;   // pose being swung to
    int _swing_step     = 0;    // 0..5 while sliding
    int _swing_dir      = 0;    // -1 left, +1 right, 0 vertical
    int _sway_index     = 0;    // 0..3 into the sway cycle
    uint32_t _next_sway   = 0;
    uint32_t _next_pose   = 0;
    uint32_t _pose_until  = 0;
    uint32_t _next_blink  = 0;
    uint32_t _blink_until = 0;
    uint32_t _next_ear    = 0;
    uint32_t _ear_until   = 0;
    bool _calm            = false;
    bool _paused          = false;
};

}  // namespace shiroko



