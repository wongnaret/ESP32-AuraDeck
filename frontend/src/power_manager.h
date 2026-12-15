/**
 * @file power_manager.h
 * @brief Quiet Hours & ESP32-S3 Deep Sleep manager for AuraDeck battery longevity.
 *
 * Displays a clean static text screen in ST7305 Low-Power Mode (0x39), holds LCD
 * control pins across Deep Sleep, and sleeps for the entire configured Quiet Hours
 * window with zero periodic wakeups — waking either at the scheduled wake time or
 * immediately when the user presses the KEY button (GPIO18).
 */

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <RTClib.h>
#include "drivers/display_st7305.h"

class UIManager;

class PowerManager {
public:
    PowerManager();

    /**
     * @brief Releases any held LCD pins from a previous deep sleep and loads NVS config.
     * @param wokenByButton true if ESP32 woke via EXT0 button press during Quiet Hours.
     */
    void begin(bool wokenByButton);

    /**
     * @brief Applies `quiet_hours` JSON object from MQTT `display_config` and saves to NVS.
     */
    void applyConfig(JsonVariantConst quietHours);

    /**
     * @brief Resets the early-wake inactivity timer whenever the user presses KEY or BOOT.
     */
    void notifyUserInteraction();

    /**
     * @brief Checks whether the given clock time falls inside the configured Quiet Hours window.
     */
    bool isInsideQuietHours(int hour, int minute) const;

    /**
     * @brief Computes exact seconds remaining from (hour, minute, second) until wake time.
     */
    uint32_t computeSleepSecondsUntilEnd(int hour, int minute, int second) const;

    /**
     * @brief Evaluates if the device should enter Deep Sleep right now.
     * @param outSleepSecs Populated with sleep duration in seconds when returning true.
     */
    bool shouldEnterDeepSleep(const DateTime& rtcNow, uint32_t nowMs, bool isPairingMode, uint32_t& outSleepSecs);

    /**
     * @brief Renders static Quiet Hours screen, switches ST7305 to Low-Power mode, and enters Deep Sleep.
     */
    void enterDeepSleep(ST7305Display& display, UIManager& ui, uint32_t sleepSecs);

    bool isEnabled() const { return m_enabled; }
    void formatEndTime(char* buf, size_t len) const;

private:
    void saveToNvs();
    static bool parseHHMM(const char* str, uint16_t& outMinutes);

    Preferences m_prefs;
    bool     m_enabled             = false;
    uint16_t m_startMin            = 22 * 60; // 22:00
    uint16_t m_endMin              = 7 * 60;  // 07:00
    uint16_t m_wakeIdleMins        = 15;
    char     m_message[52]         = "Quiet Hours";

    bool     m_earlyWakeGraceActive = false;
    uint32_t m_lastActivityMs       = 0;
    uint32_t m_bootTimeMs           = 0;
};
