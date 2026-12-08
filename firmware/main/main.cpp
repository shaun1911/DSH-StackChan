/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include <smooth_ui_toolkit.hpp>
#include <uitk/short_namespace.hpp>
#include <mooncake_log.h>
#include <mooncake.h>
#include <apps/apps.h>
#include <hal/hal.h>
#include <hal/hal_toggles.h>

using namespace mooncake;
using namespace smooth_ui_toolkit;

extern "C" void app_main(void)
{
    // Setup logger
    mclog::set_level(mclog::level_info);
    mclog::set_time_format(mclog::time_format_unix_milliseconds);

    // HAL init
    GetHAL().init();

    // Setup ui hal
    ui_hal::on_delay([](uint32_t ms) { GetHAL().delay(ms); });
    ui_hal::on_get_tick([]() { return GetHAL().millis(); });

    const bool skip_mooncake = GetHAL().getXiaozhiConfig().startAiAgentOnBoot && GetHAL().getWarmRebootTarget() < 0;

    if (!skip_mooncake) {
        // Trimmed set: launcher (home) + the DSH notification app + Setup.
        const int launcher_app_id = GetMooncake().installApp(std::make_unique<AppLauncher>());

        // This image is a DSH terminal: boot straight into the notification app.
        // Home returns to the launcher, where Setup stays reachable.
        const int dsh_app_id = GetMooncake().installApp(std::make_unique<AppDsh>());
        GetMooncake().installApp(std::make_unique<AppSetup>());

        GetMooncake().openApp(dsh_app_id);

// The launcher auto-opens at install time and keeps running; its own DVD
// screensaver would then sit on top of the DSH UI and swallow every alert.
// Close it so exactly one app owns the screen.
GetMooncake().closeApp(launcher_app_id);

        // Main loop
        while (1) {
            GetHAL().feedTheDog();
            GetHAL().updateHeapStatusLog();

            GetMooncake().update();

            if (GetHAL().isXiaozhiStartRequested()) {
                break;
            }
        }

        // Uninstall all apps and destroy mooncake
        GetMooncake().uninstallAllApps();
        DestroyMooncake();
    }

    // Start xiaozhi, never returns
    GetHAL().startXiaozhi();
}



