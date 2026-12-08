/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app_dsh.h"

#include <memory>
#include <new>
#include <utility>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string>

#include <esp_err.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <cstdio>
#include <hal/board/hal_bridge.h>
#include <hal/hal.h>
#include <mooncake_log.h>
#include <smooth_lvgl.hpp>
#include <stackchan/stackchan.h>
#include <wifi_manager.h>

#include <apps/common/shiroko/shiroko_avatar.h>

#include "dsh_audio.h"
#include "dsh_server.h"

extern void (*dsh_state_probe)(char*, size_t);
extern void (*dsh_touch_probe)();
#include "dsh_track.h"
#include "dsh_ui.h"

using namespace mooncake;
using namespace stackchan;

static const char* _tag        = "APP-DSH";
static constexpr int kPort     = 8099;
static constexpr int kBackPort = 8098;   // DSH plugin listens here for decisions
static constexpr uint32_t kDimAfterMs = 60 * 1000;
static constexpr uint8_t kAwakeBrightness = 100;  // max: the panel maps 1..100 onto 8 steps
static constexpr uint8_t kDimBrightness   = 8;    // plus the avatar's dark veil

namespace {

shiroko::ShirokoAvatar* _avatar = nullptr;

uint32_t _last_activity = 0;
uint32_t _next_idle_motion = 0;
bool _dimmed = false;
uint8_t _brightness_before_dim = 80;
uint32_t _alert_audio_ms = 0;
bool _audio_paused = false;

void set_status(const std::string& line)
{
    // No on-screen status row any more: the portrait is the whole screen. Boot
    // diagnostics go to the serial log instead.
    ESP_LOGI(_tag, "status: %s", line.c_str());
}

void mark_activity()
{
    _last_activity = GetHAL().millis();
    if (!_dimmed) {
        return;
    }
    // Wake the screen on any gesture / notification.
    _dimmed = false;
    GetHAL().setBackLightBrightness(kAwakeBrightness);
    {
        // LVGL work (scrim/zzz/status row) needs the lock; callers may be on the
        // HTTP task or the main loop, and this is not recursive.
        LvglLockGuard lock;
        if (_avatar != nullptr) {
            _avatar->set_calm(false);
        }
    }
}

void enter_screensaver()
{
    _dimmed = true;
    _brightness_before_dim = kAwakeBrightness;
    GetHAL().setBackLightBrightness(kDimBrightness);
    {
        LvglLockGuard lock;
        if (_avatar != nullptr) {
            _avatar->set_calm(true);  // slower breathing + dark veil + Zzz
        }
    }
    ESP_LOGI(_tag, "screensaver on (was %u)", _brightness_before_dim);
}

/// Small, slow servo nudge: physical liveliness that costs no render time.
/// While the screensaver is on it becomes a gentler "sleeping" sway.
void idle_motion(bool calm)
{
    const int span  = calm ? 3 : 8;                       // +-3 deg asleep, +-8 awake
    const int speed = calm ? 90 : 150;
    const int yaw   = static_cast<int>(esp_random() % (span * 2 + 1)) - span;
    const int pitch = 30 + static_cast<int>(esp_random() % 7) - 3;  // 27..33 deg
    LvglLockGuard lock;
    GetStackChan().motion().moveWithSpeed(yaw * 10, pitch * 10, speed);
    ESP_LOGI(_tag, "idle sway yaw=%d pitch=%d calm=%d", yaw, pitch, static_cast<int>(calm));
}

/// Replay the most recent clip (long-press gesture).
void replay_clip()
{
    const auto& clip = dsh_ui::last_clip();
    if (clip.pcm.empty()) {
        return;
    }
    dsh::play_pcm_async(clip.pcm.data(), clip.pcm.size(), clip.rate);
}

/// POST {request_id, decision} to the plugin that sent the notification.
/// Runs on its own task: this is called from the LVGL button callback, and a
/// blocking HTTP call there would freeze the UI for up to the 4 s timeout.
void post_decision(const std::string& request_id, bool approved)
{
    auto* job = new (std::nothrow) std::pair<std::string, bool>(request_id, approved);
    if (job == nullptr) {
        return;
    }
    const BaseType_t ok = xTaskCreate(
        [](void* arg) {
            auto* p = static_cast<std::pair<std::string, bool>*>(arg);
            const char* host = dsh::last_client_ip();
            if (host != nullptr && host[0] != '\0') {
                const std::string url =
                    "http://" + std::string(host) + ":" + std::to_string(kBackPort) + "/decision";
                const std::string body = "{\"request_id\":\"" + p->first + "\",\"decision\":\"" +
                                         (p->second ? "approve" : "deny") + "\"}";
                esp_http_client_config_t config = {};
                config.url                      = url.c_str();
                config.method                   = HTTP_METHOD_POST;
                config.timeout_ms               = 4000;
                esp_http_client_handle_t client = esp_http_client_init(&config);
                if (client != nullptr) {
                    esp_http_client_set_header(client, "Content-Type", "application/json");
                    esp_http_client_set_post_field(client, body.c_str(), static_cast<int>(body.size()));
                    const esp_err_t err = esp_http_client_perform(client);
                    ESP_LOGI(_tag, "decision %s -> %s (%s)", p->second ? "approve" : "deny", url.c_str(),
                             esp_err_to_name(err));
                    esp_http_client_cleanup(client);
                }
            } else {
                ESP_LOGW(_tag, "no client ip, cannot post decision");
            }
            delete p;
            vTaskDelete(nullptr);
        },
        "dsh_decision", 6144, job, 4, nullptr);
    if (ok != pdPASS) {
        delete job;  // task never started
    }
}

/// Runs on the HTTP task: play the cue, then paint the bubble.
void on_notification(const dsh::Notification& note)
{
    const uint32_t t_start = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    mark_activity();

    // Audio is played AFTER the text is on screen: the status line is the point.
    dsh_ui::remember_clip({note.text, note.pcm, note.pcm_rate, 0});

    std::string body;
    if (!note.title.empty()) {
        body = note.title;
        if (!note.text.empty()) {
            body += "\n" + note.text;
        }
    } else {
        body = note.text;
    }
    if (body.empty()) {
        body = note.kind;
    }

    LvglLockGuard lock;
    if (_avatar != nullptr) {
        _avatar->setSpeech(body);
    }

    if (note.kind == "need_decision" && !note.request_id.empty()) {
        dsh_ui::show_decision(note.request_id);
    } else {
        dsh_ui::hide_decision();
    }

    const uint32_t t_ui = static_cast<uint32_t>(esp_timer_get_time() / 1000);

    // Text first, then sound: the task status must never wait for audio.
    {
        const uint32_t t_audio = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        const dsh_ui::AudioMode mode = dsh_ui::audio_mode();
        // Queue only: the HTTP task must stay free for the next notification.
        if (mode != dsh_ui::AudioMode::VisualOnly && note.tone) {
            dsh::play_alert_async();
        }
        if (mode == dsh_ui::AudioMode::Normal && !note.pcm.empty()) {
            dsh::play_pcm_async(note.pcm.data(), note.pcm.size(), note.pcm_rate);
        }
        _alert_audio_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000) - t_audio;
    }
    ESP_LOGI(_tag, "notify %s: ui ready %ums (audio %ums)", note.kind.c_str(), t_ui - t_start,
             _alert_audio_ms);

    // Look around only after the alert has been delivered.
    dsh_track::begin(6000);
}

}  // namespace

AppDsh::AppDsh()
{
    setAppInfo().name = "DSH";
    static uint32_t theme_color = 0x2F6FEB;
    setAppInfo().userData       = (void*)&theme_color;
}

void AppDsh::onCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
}

void AppDsh::onOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");

    {
        LvglLockGuard lock;
        auto avatar = std::make_unique<shiroko::ShirokoAvatar>();
        avatar->init(lv_screen_active());
        _avatar = avatar.get();
        GetStackChan().attachAvatar(std::move(avatar));

        dsh_ui::attach(lv_screen_active(), lv_screen_active());

    dsh_state_probe = [](char* out, size_t len) {
        if (_avatar != nullptr) {
            _avatar->debug_info(out, len);
        } else {
            snprintf(out, len, "no avatar");
        }
    };
    }

    dsh_ui::set_replay_sink(replay_clip);
    dsh_ui::set_decision_sink(post_decision);
    dsh_ui::set_activity_sink(mark_activity);
    dsh_touch_probe = []() { mark_activity(); };

    // Second wake path: shake / pick up the robot. The panel touch path is
    // independent of LVGL hit-testing here, so at least one of them always works.
    GetHAL().onImuMotionEvent.connect([](ImuMotionEvent event) {
        if (event != ImuMotionEvent::Shake) {
            return;
        }
        mark_activity();
        if (_avatar != nullptr) {
            LvglLockGuard lock;
            _avatar->clearSpeech();
        }
    });

    // Panel backlight: 1..100 maps onto 8 hardware steps, so run it at 100.
    GetHAL().setBackLightBrightness(kAwakeBrightness, true);
    ESP_LOGI(_tag, "backlight %u", static_cast<unsigned>(GetHAL().getBackLightBrightness()));

    dsh::audio_init();

    auto& wifi = WifiManager::GetInstance();
    wifi.Initialize();
    wifi.StartStation();

    if (!dsh::server_start(kPort, on_notification)) {
        set_status("DSH · 端口占用");
        return;
    }

    for (int i = 0; i < 40 && !wifi.IsConnected(); ++i) {
        GetHAL().feedTheDog();  // a 10 s stall in onOpen trips the task watchdog
        GetHAL().delay(250);
    }
    if (wifi.IsConnected()) {
        set_status("DSH :" + std::to_string(kPort) + " · " + wifi.GetIpAddress());
        ESP_LOGI(_tag, "ready on %s:%d", wifi.GetIpAddress().c_str(), kPort);
    } else {
        set_status("DSH · Wi-Fi 未连接");
    }

    _last_activity    = GetHAL().millis();
    _next_idle_motion = _last_activity + 15000;
}

void AppDsh::onRunning()
{
    GetHAL().feedTheDog();

    const uint32_t now = GetHAL().millis();

    // Raw touch polling: bypasses LVGL hit-testing entirely, so a tap always
    // wakes the screensaver and dismisses the bubble even if some object sits
    // on top of the screen.
    {
        static uint32_t last_touch = 0;
        const auto touch = hal_bridge::get_touch_point();
        if (touch.num > 0 && now - last_touch > 400) {
            last_touch = now;
            ESP_LOGI(_tag, "raw touch x=%d y=%d", touch.x, touch.y);
            mark_activity();
            if (_avatar != nullptr) {
                LvglLockGuard lock;
                _avatar->clearSpeech();
                dsh_ui::hide_decision();
            }
        }
    }

    {
        static uint32_t last_beat = 0;
        if (now - last_beat > 20000) {
            last_beat = now;
            ESP_LOGI(_tag, "tick idle=%us dim=%d pending=%d", static_cast<unsigned>((now - _last_activity) / 1000),
                     static_cast<int>(_dimmed), static_cast<int>(dsh_ui::decision_pending()));
        }
    }

    // Screensaver: only when nothing is waiting for a decision.
    if (!_dimmed && !dsh_ui::decision_pending() && now - _last_activity > kDimAfterMs) {
        enter_screensaver();
    }

    // Keep the render thread out of the codec's way while a clip is playing.
    if (_avatar != nullptr) {
        const bool busy = dsh::audio_busy();
        if (busy != _audio_paused) {
            _audio_paused = busy;
            _avatar->set_paused(busy);
        }
    }

    // Alert window: turn toward whoever is moving in front of the camera.
    dsh_track::tick();

    // Idle servo motion keeps the robot physically alive for free.
    if (now >= _next_idle_motion && !dsh_track::active()) {
        idle_motion(_dimmed);
        // Asleep: more frequent but much smaller sway, like breathing in a doze.
        _next_idle_motion = now + (_dimmed ? 8000 + (esp_random() % 10000) : 12000 + (esp_random() % 18000));
    }
}

void AppDsh::onClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");
    dsh::server_stop();
    _avatar       = nullptr;
}


























