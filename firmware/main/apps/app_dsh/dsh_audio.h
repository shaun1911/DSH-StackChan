/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Speaker path for DSH notifications.
 *
 * Playback runs on its own worker task: the HTTP task must never block on a
 * multi-second clip, otherwise a second notification would queue behind it.
 */

#pragma once
#include <cstddef>
#include <cstdint>

namespace dsh {

/// Start the codec and the playback worker. Safe to call twice.
bool audio_init();

/// Output sample rate of the board codec (host must resample to this).
int output_rate();

/// Queue the two-tone alert (non-blocking).
void play_alert_async();

/// Queue 16-bit mono PCM (copied; non-blocking). Resampled by the worker.
void play_pcm_async(const int16_t* pcm, size_t samples, int rate);

/// True while the worker is feeding the codec.
bool audio_busy();

/// Speaker volume, 0..100.
bool set_volume(int level);
int volume();

}  // namespace dsh

