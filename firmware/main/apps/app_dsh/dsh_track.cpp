/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "dsh_track.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <board.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <hal/hal.h>
#include <linux/videodev2.h>
#include <stackchan/stackchan.h>

#include <hal/board/stackchan_camera.h>

static const char* _tag = "DSH-TRACK";

namespace dsh_track {
namespace {

constexpr int kGridW        = 80;      // luma grid: 80x60 max, subsampled
constexpr int kGridH        = 60;
constexpr uint32_t kSampleMs = 250;    // 4 fps is plenty for a desk robot
constexpr int kMoveThreshold = 120;    // pixels of change that count as "someone moved"
constexpr float kYawPerUnit  = 0.42f;  // grid cells -> degrees
constexpr int kYawLimit      = 32;
constexpr int kDeadZone      = 6;
constexpr uint32_t kMoveCooldownMs = 900;

std::vector<uint8_t> _prev;
std::vector<uint8_t> _cur;
int _prev_w = 0;
int _prev_h = 0;

uint32_t _until_ms     = 0;
uint32_t _last_sample  = 0;
uint32_t _last_move    = 0;

bool elapsed(uint32_t now, uint32_t deadline)
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

/// Pull one frame and reduce it to a small luma grid.
bool grab_luma(int& gw, int& gh)
{
    auto* camera = static_cast<StackChanCamera*>(Board::GetInstance().GetCamera());
    if (camera == nullptr) {
        return false;
    }
    if (!camera->StreamCaptures()) {
        return false;
    }
    auto lock = camera->TryLockFrame();
    if (!lock.owns_lock()) {
        return false;
    }

    const uint8_t* data = camera->GetFrameData();
    const int w         = camera->GetFrameWidth();
    const int h         = camera->GetFrameHeight();
    const auto format   = camera->GetFrameFormat();
    if (data == nullptr || w <= 0 || h <= 0) {
        return false;
    }

    static bool logged = false;
    if (!logged) {
        logged = true;
        ESP_LOGI(_tag, "frame %dx%d fmt=0x%08x", w, h, static_cast<unsigned>(format));
    }

    const int step_x = std::max(1, w / kGridW);
    const int step_y = std::max(1, h / kGridH);
    gw               = (w + step_x - 1) / step_x;
    gh               = (h + step_y - 1) / step_y;
    if (gw <= 0 || gh <= 0) {
        return false;
    }
    _cur.assign(static_cast<size_t>(gw) * gh, 0);

    for (int gy = 0; gy < gh; ++gy) {
        const int sy = gy * step_y;
        for (int gx = 0; gx < gw; ++gx) {
            const int sx = gx * step_x;
            const size_t idx = static_cast<size_t>(sx) + static_cast<size_t>(sy) * w;
            uint8_t luma     = 0;

            switch (format) {
                case V4L2_PIX_FMT_GREY:
                    luma = data[idx];
                    break;
                case V4L2_PIX_FMT_RGB565:
                case V4L2_PIX_FMT_RGB565X: {
                    const uint8_t* px = data + idx * 2;
                    const uint16_t v  = (format == V4L2_PIX_FMT_RGB565X)
                                            ? static_cast<uint16_t>((px[0] << 8) | px[1])
                                            : static_cast<uint16_t>((px[1] << 8) | px[0]);
                    const int r = ((v >> 11) & 0x1F) * 255 / 31;
                    const int g = ((v >> 5) & 0x3F) * 255 / 63;
                    const int b = (v & 0x1F) * 255 / 31;
                    luma        = static_cast<uint8_t>((r * 77 + g * 151 + b * 28) >> 8);
                    break;
                }
                case V4L2_PIX_FMT_YUYV:
                case V4L2_PIX_FMT_UYVY: {
                    const size_t base = (idx / 2) * 4;
                    const bool uyvy   = format == V4L2_PIX_FMT_UYVY;
                    luma              = data[base + (uyvy ? 1 : 0)];
                    break;
                }
                default:
                    return false;
            }
            _cur[static_cast<size_t>(gx) + static_cast<size_t>(gy) * gw] = luma;
        }
    }
    return true;
}

}  // namespace

bool active()
{
    return _until_ms != 0 && !elapsed(GetHAL().millis(), _until_ms);
}

void begin(uint32_t duration_ms)
{
    _until_ms    = GetHAL().millis() + duration_ms;
    _last_sample = 0;  // sample immediately
    ESP_LOGI(_tag, "tracking window %u ms", static_cast<unsigned>(duration_ms));
}

void tick()
{
    const uint32_t now = GetHAL().millis();
    if (_until_ms == 0) {
        return;
    }
    if (elapsed(now, _until_ms)) {
        _until_ms = 0;
        _prev.clear();
        ESP_LOGI(_tag, "tracking window closed");
        return;
    }
    if (now - _last_sample < kSampleMs) {
        return;
    }
    _last_sample = now;

    int gw = 0;
    int gh = 0;
    if (!grab_luma(gw, gh)) {
        return;
    }

    if (_prev_w != gw || _prev_h != gh || _prev.size() != _cur.size()) {
        _prev    = _cur;
        _prev_w  = gw;
        _prev_h  = gh;
        return;  // first frame only seeds the reference
    }

    // Frame difference -> centroid of the moving region.
    long sum_x = 0;
    int count  = 0;
    for (int y = 0; y < gh; ++y) {
        for (int x = 0; x < gw; ++x) {
            const size_t i = static_cast<size_t>(x) + static_cast<size_t>(y) * gw;
            const int diff = std::abs(static_cast<int>(_cur[i]) - static_cast<int>(_prev[i]));
            if (diff > 18) {
                sum_x += x;
                ++count;
            }
        }
    }
    _prev = _cur;

    static uint32_t s_n = 0;
    if ((++s_n % 4) == 0) {
        ESP_LOGI(_tag, "sample #%u moving=%d", static_cast<unsigned>(s_n), count);
    }

    // Whole-frame change means the head (and so the camera) moved, not a person.
    if (count > (gw * gh) * 45 / 100) {
        return;
    }
    if (count < kMoveThreshold) {
        return;
    }
    if (now - _last_move < kMoveCooldownMs) {
        return;
    }

    const float cx = static_cast<float>(sum_x) / count;
    const float dx = cx - (gw - 1) * 0.5f;
    int yaw        = static_cast<int>(dx * kYawPerUnit);
    yaw            = std::max(-kYawLimit, std::min(kYawLimit, yaw));
    if (std::abs(yaw) < kDeadZone) {
        return;
    }

    _last_move = now;
    {
        LvglLockGuard lock;
        GetStackChan().motion().moveWithSpeed(yaw * 10, 30 * 10, 220);
    }
    ESP_LOGI(_tag, "motion at x=%.1f (%d px) -> yaw=%d", cx, count, yaw);
}

}  // namespace dsh_track


