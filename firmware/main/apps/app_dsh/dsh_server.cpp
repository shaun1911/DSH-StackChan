/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "dsh_server.h"

#include <cstdlib>
#include <cstring>

#include <arpa/inet.h>
#include <esp_heap_caps.h>
#include <hal/hal.h>
#include <smooth_lvgl.hpp>
#include <esp_http_server.h>
#include <esp_log.h>
#include <mbedtls/base64.h>

#include "cJSON.h"
#include "dsh_audio.h"

// Set by the app so the HTTP task can read avatar state.
void (*dsh_state_probe)(char*, size_t) = nullptr;
void (*dsh_touch_probe)()             = nullptr;
#include "dsh_track.h"

// The track handler lives here; keep the cast-free bridge in one place.
inline void dsh_track_begin(uint32_t ms)
{
    dsh_track::begin(ms);
}

static const char* _tag = "DSH-SRV";
static httpd_handle_t _server   = nullptr;
static dsh::NotifyHandler _sink = nullptr;
static char _client_ip[16] = {0};

namespace {

/// Read the whole request body into a PSRAM buffer (NUL terminated).
char* read_body(httpd_req_t* req)
{
    const size_t len = req->content_len;
    if (len == 0 || len > 512 * 1024) {
        return nullptr;
    }
    auto* buf = static_cast<char*>(heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM));
    if (buf == nullptr) {
        buf = static_cast<char*>(malloc(len + 1));
    }
    if (buf == nullptr) {
        return nullptr;
    }

    size_t got = 0;
    while (got < len) {
        const int n = httpd_req_recv(req, buf + got, len - got);
        if (n <= 0) {
            free(buf);
            return nullptr;
        }
        got += static_cast<size_t>(n);
    }
    buf[len] = '\0';
    return buf;
}

void reply_json(httpd_req_t* req, const char* body, const char* status = "200 OK")
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, body);
}

esp_err_t handle_health(httpd_req_t* req)
{
    char body[128];
    snprintf(body, sizeof(body), "{\"ok\":true,\"rate\":%d,\"level\":%d,\"vol\":%d,\"app\":\"dsh\"}", dsh::output_rate(),
             static_cast<int>(GetHAL().getBackLightBrightness()), dsh::volume());
    reply_json(req, body);
    return ESP_OK;
}

/// POST /track {"ms":20000} — open a tracking window for manual testing.
esp_err_t handle_track(httpd_req_t* req)
{
    char* body = read_body(req);
    int ms     = 8000;
    if (body != nullptr) {
        cJSON* root = cJSON_Parse(body);
        if (root != nullptr) {
            cJSON* item = cJSON_GetObjectItem(root, "ms");
            if (item != nullptr && cJSON_IsNumber(item) && item->valueint > 0) {
                ms = item->valueint;
            }
            cJSON_Delete(root);
        }
        free(body);
    }
    dsh_track_begin(static_cast<uint32_t>(ms));
    reply_json(req, "{\"ok\":true}");
    return ESP_OK;
}

/// POST /volume {"level":0..100} — runtime speaker volume.
esp_err_t handle_volume(httpd_req_t* req)
{
    char* body = read_body(req);
    int level  = -1;
    if (body != nullptr) {
        cJSON* root = cJSON_Parse(body);
        if (root != nullptr) {
            cJSON* item = cJSON_GetObjectItem(root, "level");
            if (item != nullptr && cJSON_IsNumber(item)) {
                level = item->valueint;
            }
            cJSON_Delete(root);
        }
        free(body);
    }
    if (!dsh::set_volume(level)) {
        reply_json(req, "{\"ok\":false,\"error\":\"level 0..100\"}", "400 Bad Request");
        return ESP_FAIL;
    }
    char out[64];
    snprintf(out, sizeof(out), "{\"ok\":true,\"level\":%d}", dsh::volume());
    reply_json(req, out);
    return ESP_OK;
}

/// POST /touch — diagnostic: fires the same activity path a real tap would.
esp_err_t handle_touch(httpd_req_t* req)
{
    if (dsh_touch_probe != nullptr) {
        dsh_touch_probe();
    }
    reply_json(req, "{\"ok\":true}");
    return ESP_OK;
}

/// GET /state — avatar/image diagnostics.
esp_err_t handle_state(httpd_req_t* req)
{
    char info[256] = "n/a";
    char body[384];  // 256-char info plus the JSON wrapper
    if (dsh_state_probe != nullptr) {
        dsh_state_probe(info, sizeof(info));
    }
    snprintf(body, sizeof(body), "{\"ok\":true,\"avatar\":\"%s\"}", info);
    reply_json(req, body);
    return ESP_OK;
}

/// GET /shot — raw RGB565 dump of the active screen (debugging aid).
esp_err_t handle_shot(httpd_req_t* req)
{
    lv_draw_buf_t* buf = nullptr;
    {
        LvglLockGuard lock;
        buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    }
    if (buf == nullptr || buf->data == nullptr) {
        reply_json(req, "{\"ok\":false,\"error\":\"snapshot\"}", "500 Internal Server Error");
        return ESP_FAIL;
    }

    char header[96];
    snprintf(header, sizeof(header), "{\"w\":%u,\"h\":%u,\"cf\":%u,\"stride\":%u}", static_cast<unsigned>(buf->header.w),
             static_cast<unsigned>(buf->header.h), static_cast<unsigned>(buf->header.cf),
             static_cast<unsigned>(buf->header.stride));
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "X-Shot-Info", header);

    size_t bytes_per_px = 2;
    switch (buf->header.cf) {
        case LV_COLOR_FORMAT_ARGB8888:
        case LV_COLOR_FORMAT_XRGB8888:
            bytes_per_px = 4;
            break;
        default:
            bytes_per_px = 2;
            break;
    }

    const size_t img_bytes = static_cast<size_t>(buf->header.stride) * buf->header.h;
    constexpr size_t kChunk = 4096;
    for (size_t off = 0; off < img_bytes; off += kChunk) {
        const size_t n = (off + kChunk <= img_bytes) ? kChunk : (img_bytes - off);
        if (httpd_resp_send_chunk(req, reinterpret_cast<const char*>(buf->data + off), n) != ESP_OK) {
            break;
        }
    }
    httpd_resp_send_chunk(req, nullptr, 0);
    lv_draw_buf_destroy(buf);
    return ESP_OK;
}

/// POST /brightness {"level":0..100} — quick tuning without reflashing.
esp_err_t handle_brightness(httpd_req_t* req)
{
    char* body = read_body(req);
    int level  = -1;
    if (body != nullptr) {
        cJSON* root = cJSON_Parse(body);
        if (root != nullptr) {
            cJSON* item = cJSON_GetObjectItem(root, "level");
            if (item != nullptr && cJSON_IsNumber(item)) {
                level = item->valueint;
            }
            cJSON_Delete(root);
        }
        free(body);
    }
    if (level < 0 || level > 100) {
        reply_json(req, "{\"ok\":false,\"error\":\"level 0..100\"}", "400 Bad Request");
        return ESP_FAIL;
    }
    GetHAL().setBackLightBrightness(static_cast<uint8_t>(level), true);

    char out[64];
    snprintf(out, sizeof(out), "{\"ok\":true,\"level\":%d}", level);
    reply_json(req, out);
    return ESP_OK;
}

esp_err_t handle_notify(httpd_req_t* req)
{
    char* body = read_body(req);
    if (body == nullptr) {
        reply_json(req, "{\"ok\":false,\"error\":\"body\"}", "400 Bad Request");
        return ESP_FAIL;
    }

    dsh::Notification note;
    cJSON* root = cJSON_Parse(body);
    if (root == nullptr) {
        free(body);
        reply_json(req, "{\"ok\":false,\"error\":\"json\"}", "400 Bad Request");
        return ESP_FAIL;
    }

    auto get_str = [&](const char* key) -> std::string {
        cJSON* item = cJSON_GetObjectItem(root, key);
        return (item != nullptr && cJSON_IsString(item) && item->valuestring != nullptr) ? item->valuestring : "";
    };
    note.kind = get_str("kind");
    note.request_id = get_str("request_id");
    note.title = get_str("title");
    note.text = get_str("text");
    if (note.kind.empty()) {
        note.kind = "info";
    }

    cJSON* tone = cJSON_GetObjectItem(root, "tone");
    note.tone   = (tone == nullptr) ? true : cJSON_IsTrue(tone);

    cJSON* rate = cJSON_GetObjectItem(root, "pcm_rate");
    if (rate != nullptr && cJSON_IsNumber(rate) && rate->valueint > 0) {
        note.pcm_rate = rate->valueint;
    }

    cJSON* pcm_b64 = cJSON_GetObjectItem(root, "pcm_b64");
    if (pcm_b64 != nullptr && cJSON_IsString(pcm_b64) && pcm_b64->valuestring != nullptr) {
        const size_t b64_len = strlen(pcm_b64->valuestring);
        const size_t cap     = b64_len / 4 * 3 + 4;
        auto* raw            = static_cast<uint8_t*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
        if (raw == nullptr) {
            raw = static_cast<uint8_t*>(malloc(cap));
        }
        if (raw != nullptr) {
            size_t out_len = 0;
            if (mbedtls_base64_decode(raw, cap, &out_len, reinterpret_cast<const uint8_t*>(pcm_b64->valuestring),
                                      b64_len) == 0) {
                note.pcm.assign(reinterpret_cast<int16_t*>(raw), reinterpret_cast<int16_t*>(raw + (out_len & ~1u)));
            }
            free(raw);
        }
    }

    cJSON_Delete(root);
    free(body);

    ESP_LOGI(_tag, "notify kind=%s text_len=%u pcm=%u samples", note.kind.c_str(),
             static_cast<unsigned>(note.text.size()), static_cast<unsigned>(note.pcm.size()));

    // Remember who asked, so approve/deny can be posted straight back.
    {
        struct sockaddr_in addr = {};
        socklen_t len = sizeof(addr);
        int fd = httpd_req_to_sockfd(req);
        if (fd >= 0 && getpeername(fd, reinterpret_cast<struct sockaddr*>(&addr), &len) == 0) {
            inet_ntop(AF_INET, &addr.sin_addr, _client_ip, sizeof(_client_ip));
        }
    }

    // Reply before rendering/playing: the alert path can take seconds of audio
    // and the sender must not be blocked by it.
    reply_json(req, "{\"ok\":true}");

    if (_sink) {
        _sink(note);
    }
    return ESP_OK;
}

}  // namespace

namespace dsh {

bool server_start(int port, NotifyHandler handler)
{
    if (_server != nullptr) {
        return true;
    }
    _sink = std::move(handler);

    httpd_config_t config           = HTTPD_DEFAULT_CONFIG();
    config.server_port              = port;
    config.max_uri_handlers         = 12;  // 8 in use; headroom so new routes are not silently dropped
    config.max_open_sockets         = 3;
    config.lru_purge_enable         = true;
    config.stack_size               = 8192;
    config.recv_wait_timeout        = 15;
    config.send_wait_timeout        = 15;

    esp_err_t err = httpd_start(&_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(_tag, "httpd_start failed: %s", esp_err_to_name(err));
        _server = nullptr;
        return false;
    }

    static const httpd_uri_t health_uri = {
        .uri = "/health", .method = HTTP_GET, .handler = handle_health, .user_ctx = nullptr};
    static const httpd_uri_t notify_uri = {
        .uri = "/notify", .method = HTTP_POST, .handler = handle_notify, .user_ctx = nullptr};
    httpd_register_uri_handler(_server, &health_uri);
    static const httpd_uri_t track_uri = {
        .uri = "/track", .method = HTTP_POST, .handler = handle_track, .user_ctx = nullptr};
    static const httpd_uri_t brightness_uri = {
        .uri = "/brightness", .method = HTTP_POST, .handler = handle_brightness, .user_ctx = nullptr};
    httpd_register_uri_handler(_server, &notify_uri);
    httpd_register_uri_handler(_server, &track_uri);
    httpd_register_uri_handler(_server, &brightness_uri);
    static const httpd_uri_t shot_uri = {
        .uri = "/shot", .method = HTTP_GET, .handler = handle_shot, .user_ctx = nullptr};
    httpd_register_uri_handler(_server, &shot_uri);
    static const httpd_uri_t state_uri = {
        .uri = "/state", .method = HTTP_GET, .handler = handle_state, .user_ctx = nullptr};
    httpd_register_uri_handler(_server, &state_uri);
    static const httpd_uri_t volume_uri = {
        .uri = "/volume", .method = HTTP_POST, .handler = handle_volume, .user_ctx = nullptr};
    httpd_register_uri_handler(_server, &volume_uri);
    static const httpd_uri_t touch_uri = {
        .uri = "/touch", .method = HTTP_POST, .handler = handle_touch, .user_ctx = nullptr};
    httpd_register_uri_handler(_server, &touch_uri);

    ESP_LOGI(_tag, "listening on :%d", port);
    return true;
}

const char* last_client_ip()
{
    return _client_ip;
}

void server_stop()
{
    if (_server != nullptr) {
        httpd_stop(_server);
        _server = nullptr;
    }
    _sink = nullptr;
}

}  // namespace dsh











