/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "dsh_audio.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

#include <board.h>
#include <audio_codec.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

static const char* _tag = "DSH-AUDIO";
static bool _ready       = false;
static int _out_rate     = 16000;
static int _volume       = 90;   // 75 was too quiet on the CoreS3 speaker

namespace dsh {
namespace {

struct Job {
    bool alert = true;
    int16_t* pcm = nullptr;
    size_t samples = 0;
    int rate = 16000;
};

QueueHandle_t _queue = nullptr;
std::atomic<bool> _busy{false};

void free_job(Job& job)
{
    if (job.pcm != nullptr) {
        free(job.pcm);
        job.pcm = nullptr;
    }
}

/// Play 16-bit mono PCM; resamples if `rate` differs from the codec rate.
void play_pcm_now(const int16_t* pcm, size_t samples, int rate)
{
    auto codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr || pcm == nullptr || samples == 0) {
        return;
    }
    if (!codec->output_enabled()) {
        codec->EnableOutput(true);
    }

    std::vector<int16_t> out;
    if (rate == _out_rate || rate <= 0) {
        out.assign(pcm, pcm + samples);
    } else {
        const size_t n = static_cast<size_t>(static_cast<double>(samples) * _out_rate / rate);
        out.resize(n);
        const double step = static_cast<double>(samples) / static_cast<double>(n);
        for (size_t i = 0; i < n; ++i) {
            const double pos = i * step;
            const size_t idx = static_cast<size_t>(pos);
            const double frac = pos - idx;
            const int16_t a = pcm[idx < samples ? idx : samples - 1];
            const int16_t b = pcm[(idx + 1) < samples ? idx + 1 : samples - 1];
            out[i] = static_cast<int16_t>(a + (b - a) * frac);
        }
    }

    const uint32_t t0 = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    // Reuse one chunk buffer: allocating/freeing ~1 KB per 512 samples churned
    // the heap dozens of times per second.
    static std::vector<int16_t> chunk;
    chunk.resize(512);
    constexpr size_t kChunk = 512;
    for (size_t off = 0; off < out.size(); off += kChunk) {
        const size_t n = std::min(kChunk, out.size() - off);
        chunk.resize(n);
        memcpy(chunk.data(), out.data() + off, n * sizeof(int16_t));
        codec->OutputData(chunk);
    }
    const uint32_t spent    = static_cast<uint32_t>(esp_timer_get_time() / 1000) - t0;
    const uint32_t expected = static_cast<uint32_t>(out.size() * 1000ULL / _out_rate);
    ESP_LOGI(_tag, "pcm %u: feed %ums / playback %ums%s", static_cast<unsigned>(out.size()), spent, expected,
             (spent * 100 > expected * 130) ? "  [SLOW]" : "");
}

void play_alert_now()
{
    auto codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) {
        return;
    }
    if (!codec->output_enabled()) {
        codec->EnableOutput(true);
    }
    constexpr float kTwoPi = 6.2831853f;
    constexpr int kMs      = 90;
    auto tone = [&](float freq) {
        const int n = _out_rate * kMs / 1000;
        std::vector<int16_t> buf(n);
        for (int i = 0; i < n; ++i) {
            const float t    = static_cast<float>(i) / _out_rate;
            const float fade = std::min(1.0f, std::min(i, n - i) / (0.02f * _out_rate));
            buf[i] = static_cast<int16_t>(8000.0f * fade * sinf(kTwoPi * freq * t));
        }
        codec->OutputData(buf);
    };
    tone(880.0f);
    tone(1180.0f);
}

void worker(void*)
{
    for (;;) {
        Job job{};
        if (xQueueReceive(_queue, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        _busy.store(true);
        // Apply the requested volume here, on the audio task: calling the codec
        // from the HTTP task while this worker writes would race.
        if (auto codec = Board::GetInstance().GetAudioCodec()) {
            codec->SetOutputVolume(_volume);
        }
        if (job.pcm != nullptr) {
            play_pcm_now(job.pcm, job.samples, job.rate);
        } else if (job.alert) {
            play_alert_now();
        }
        free_job(job);
        if (uxQueueMessagesWaiting(_queue) == 0) {
            _busy.store(false);
        }
    }
}

bool enqueue(const Job& job)
{
    if (_queue == nullptr) {
        return false;
    }
    if (xQueueSend(_queue, &job, pdMS_TO_TICKS(200)) != pdTRUE) {
        ESP_LOGW(_tag, "queue full, dropping audio");
        return false;
    }
    return true;
}

}  // namespace

bool audio_init()
{
    if (_ready) {
        return true;
    }
    auto codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) {
        ESP_LOGE(_tag, "no audio codec on this board");
        return false;
    }
    codec->Start();
    codec->SetOutputVolume(_volume);
    codec->EnableOutput(true);
    _out_rate = codec->output_sample_rate();

    _queue = xQueueCreate(2, sizeof(Job));
    if (_queue == nullptr) {
        ESP_LOGE(_tag, "queue alloc failed");
        return false;
    }
    xTaskCreate(worker, "dsh_audio", 4096, nullptr, 5, nullptr);

    _ready = true;
    ESP_LOGI(_tag, "codec ready, out_rate=%d, async worker up", _out_rate);
    return true;
}

int output_rate()
{
    return _out_rate;
}

void play_alert_async()
{
    if (!audio_init()) {
        return;
    }
    Job job{};
    job.alert = true;
    enqueue(job);
}

void play_pcm_async(const int16_t* pcm, size_t samples, int rate)
{
    if (!audio_init() || pcm == nullptr || samples == 0) {
        return;
    }
    auto* copy = static_cast<int16_t*>(heap_caps_malloc(samples * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    if (copy == nullptr) {
        copy = static_cast<int16_t*>(malloc(samples * sizeof(int16_t)));
    }
    if (copy == nullptr) {
        ESP_LOGW(_tag, "no memory for %u samples", static_cast<unsigned>(samples));
        return;
    }
    memcpy(copy, pcm, samples * sizeof(int16_t));

    Job job{};
    job.alert   = false;
    job.pcm     = copy;
    job.samples = samples;
    job.rate    = rate;
    if (!enqueue(job)) {
        free(copy);
    }
}

bool audio_busy()
{
    return _busy.load();
}

bool set_volume(int level)
{
    if (level < 0 || level > 100) {
        return false;
    }
    // Only store it; the audio worker applies it before the next clip (the codec
    // is not safe to poke from the HTTP task while a clip is being fed).
    _volume = level;
    ESP_LOGI(_tag, "volume -> %d (applied on next clip)", level);
    return true;
}

int volume()
{
    return _volume;
}

}  // namespace dsh

