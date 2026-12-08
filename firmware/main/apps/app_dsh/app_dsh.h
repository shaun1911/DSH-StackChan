/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once
#include <mooncake.h>

/**
 * @brief DSH notification app
 *
 * Listens on the LAN for notifications pushed by the DSH plugin
 * (`task_done` / `need_decision`) and renders them on the 神宫白子 avatar with a
 * speech bubble, a two-tone alert and an optional spoken PCM clip.
 */
class AppDsh : public mooncake::AppAbility {
public:
    AppDsh();

    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;
};
