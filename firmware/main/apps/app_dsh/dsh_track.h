/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * On-demand "look at the person" tracking.
 *
 * Only runs inside an alert window: when a DSH notification arrives we open the
 * camera for a few seconds, diff consecutive frames to find where the motion is,
 * and turn the head that way. Idle cost is zero because nothing is sampled while
 * the window is closed.
 */

#pragma once
#include <cstdint>

namespace dsh_track {

/// Open a tracking window for `duration_ms`. Safe to call repeatedly.
void begin(uint32_t duration_ms);

/// Sample one frame if the window is open and the throttle allows it.
void tick();

bool active();

}  // namespace dsh_track
