/**
 * @file power_manager.cpp
 * @brief Implementation of Quiet Hours & ESP32-S3 Deep Sleep manager.
 */

#include "power_manager.h"
#include "config.h"
#include "ui/ui_manager.h"
#include <WiFi.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>

static const char* PWR_NVS_NS = "auradeck_pwr";
static const uint32_t BOOT_GRACE_MS = 20000; // 20s grace after boot so MQTT config updates can arrive

PowerManager::PowerManager() {}

bool PowerManager::parseHHMM(const char* str, uint16_t& outMinutes) {
    if (!str || strlen(str) < 4) return false;
    int hh = -1, mm = -1;
    if (sscanf(str, "%d:%d", &hh, &mm) == 2 && hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59) {
        outMinutes = (uint16_t)(hh * 60 + mm);
        return true;
    }
    return false;
}

void PowerManager::begin(bool wokenByButton) {
    // Release any GPIO holds from a previous Deep Sleep before display initialization
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis((gpio_num_t)PIN_LCD_RESET);
    gpio_hold_dis((gpio_num_t)PIN_LCD_CS);
    rtc_gpio_deinit((gpio_num_t)PIN_KEY_BUTTON);

    m_prefs.begin(PWR_NVS_NS, true); // read-only
    m_enabled      = m_prefs.getBool("enabled", false);
    m_startMin     = m_prefs.getUShort("start_min", 22 * 60);
    m_endMin       = m_prefs.getUShort("end_min", 7 * 60);
    m_wakeIdleMins = m_prefs.getUShort("wake_idle", 15);
    String msg     = m_prefs.getString("message", "Quiet Hours");
    m_prefs.end();

    if (m_startMin >= 1440) m_startMin = 22 * 60;
    if (m_endMin >= 1440) m_endMin = 7 * 60;
    if (m_wakeIdleMins < 1) m_wakeIdleMins = 1;
    if (m_wakeIdleMins > 180) m_wakeIdleMins = 180;
    strncpy(m_message, msg.c_str(), sizeof(m_message) - 1);
    m_message[sizeof(m_message) - 1] = '\0';

    m_bootTimeMs = millis();
    m_lastActivityMs = m_bootTimeMs;
    m_earlyWakeGraceActive = wokenByButton;

    Serial.printf("🌙 [Power] Loaded NVS Quiet Hours: enabled=%d, %02u:%02u -> %02u:%02u, wake_idle=%um, earlyWake=%d\n",
                  (int)m_enabled, m_startMin / 60, m_startMin % 60,
                  m_endMin / 60, m_endMin % 60, (unsigned)m_wakeIdleMins, (int)m_earlyWakeGraceActive);
}

void PowerManager::saveToNvs() {
    m_prefs.begin(PWR_NVS_NS, false); // read-write
    m_prefs.putBool("enabled", m_enabled);
    m_prefs.putUShort("start_min", m_startMin);
    m_prefs.putUShort("end_min", m_endMin);
    m_prefs.putUShort("wake_idle", m_wakeIdleMins);
    m_prefs.putString("message", m_message);
    m_prefs.end();
}

void PowerManager::applyConfig(JsonVariantConst quietHours) {
    if (quietHours.isNull() || !quietHours.is<JsonObjectConst>()) return;

    if (quietHours.containsKey("enabled")) {
        m_enabled = quietHours["enabled"] | false;
    }
    if (quietHours.containsKey("start")) {
        uint16_t parsed = m_startMin;
        if (parseHHMM(quietHours["start"] | "", parsed)) {
            m_startMin = parsed;
        }
    }
    if (quietHours.containsKey("end")) {
        uint16_t parsed = m_endMin;
        if (parseHHMM(quietHours["end"] | "", parsed)) {
            m_endMin = parsed;
        }
    }
    if (quietHours.containsKey("wake_idle_mins")) {
        int v = quietHours["wake_idle_mins"] | 15;
        if (v < 1) v = 1;
        if (v > 180) v = 180;
        m_wakeIdleMins = (uint16_t)v;
    }
    if (quietHours.containsKey("message")) {
        const char* msg = quietHours["message"] | "Quiet Hours";
        if (msg && msg[0] != '\0') {
            strncpy(m_message, msg, sizeof(m_message) - 1);
            m_message[sizeof(m_message) - 1] = '\0';
        }
    }

    saveToNvs();
    Serial.printf("🌙 [Power] Applied & saved Quiet Hours: enabled=%d, %02u:%02u -> %02u:%02u, wake_idle=%um, msg='%s'\n",
                  (int)m_enabled, m_startMin / 60, m_startMin % 60,
                  m_endMin / 60, m_endMin % 60, (unsigned)m_wakeIdleMins, m_message);
}

void PowerManager::notifyUserInteraction() {
    m_lastActivityMs = millis();
    if (m_enabled) {
        m_earlyWakeGraceActive = true;
    }
}

void PowerManager::formatEndTime(char* buf, size_t len) const {
    snprintf(buf, len, "%02u:%02u", m_endMin / 60, m_endMin % 60);
}

bool PowerManager::isInsideQuietHours(int hour, int minute) const {
    if (m_startMin == m_endMin) return false;
    int nowMin = hour * 60 + minute;
    if (m_startMin > m_endMin) {
        // Overnight window (e.g. 22:00 -> 07:00)
        return (nowMin >= (int)m_startMin) || (nowMin < (int)m_endMin);
    } else {
        // Same-day window (e.g. 13:00 -> 14:30)
        return (nowMin >= (int)m_startMin) && (nowMin < (int)m_endMin);
    }
}

uint32_t PowerManager::computeSleepSecondsUntilEnd(int hour, int minute, int second) const {
    int nowSecs = hour * 3600 + minute * 60 + second;
    int endSecs = (int)m_endMin * 60;
    int diff = endSecs - nowSecs;
    if (diff <= 0) {
        diff += 24 * 3600;
    }
    if (diff < 60) diff = 60; // Minimum 60s safety floor
    return (uint32_t)diff;
}

bool PowerManager::shouldEnterDeepSleep(const DateTime& rtcNow, uint32_t nowMs, bool isPairingMode, uint32_t& outSleepSecs) {
    if (!m_enabled || isPairingMode) return false;

    // Never sleep on an unsynced RTC clock
    if (rtcNow.year() < 2024 || rtcNow.hour() > 23 || rtcNow.minute() > 59) {
        return false;
    }

    if (!isInsideQuietHours(rtcNow.hour(), rtcNow.minute())) {
        // Outside quiet hours -> reset any early-wake grace flag for next cycle
        m_earlyWakeGraceActive = false;
        return false;
    }

    // Boot grace period: give Wi-Fi & MQTT time to connect and deliver any updated config
    // Signed diff guards against uint32_t underflow if `nowMs` was captured earlier in the same loop()
    if ((int32_t)(nowMs - m_bootTimeMs) < 0 || (uint32_t)(nowMs - m_bootTimeMs) < BOOT_GRACE_MS) {
        return false;
    }

    // Early-wake / user interaction grace period
    if (m_earlyWakeGraceActive) {
        if ((int32_t)(nowMs - m_lastActivityMs) < 0) {
            return false;
        }
        uint32_t graceMs = (uint32_t)m_wakeIdleMins * 60000UL;
        if ((uint32_t)(nowMs - m_lastActivityMs) < graceMs) {
            return false;
        }
    }

    outSleepSecs = computeSleepSecondsUntilEnd(rtcNow.hour(), rtcNow.minute(), rtcNow.second());
    return true;
}

void PowerManager::enterDeepSleep(ST7305Display& display, UIManager& ui, uint32_t sleepSecs) {
    char endBuf[8];
    formatEndTime(endBuf, sizeof(endBuf));

    Serial.printf("💤 [Power] Entering Quiet Hours Deep Sleep for %lu seconds (until %s)...\n",
                  (unsigned long)sleepSecs, endBuf);

    // 1. Render crisp static text sleep screen (no live clock -> zero periodic wakeups needed)
    ui.drawQuietSleepScreen(m_message, endBuf);
    lv_refr_now(nullptr);
    delay(150);

    // 2. Switch ST7305 RLCD to Low-Power Voltage Mode (0x39) while keeping image visible
    display.setLowPowerMode(true);
    delay(50);

    // 3. Shut down Wi-Fi radio cleanly to eliminate idle RF draw
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(30);

    // 4. Hold LCD RESET & CS HIGH during Deep Sleep so ST7305 retains static image without glitching
    digitalWrite(PIN_LCD_RESET, HIGH);
    digitalWrite(PIN_LCD_CS, HIGH);
    gpio_hold_en((gpio_num_t)PIN_LCD_RESET);
    gpio_hold_en((gpio_num_t)PIN_LCD_CS);
    gpio_deep_sleep_hold_en();

    // 5. Configure wake sources: scheduled timer OR single press of KEY button (GPIO18, active LOW)
    rtc_gpio_pullup_en((gpio_num_t)PIN_KEY_BUTTON);
    rtc_gpio_pulldown_dis((gpio_num_t)PIN_KEY_BUTTON);
    esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_KEY_BUTTON, 0);
    esp_sleep_enable_timer_wakeup((uint64_t)sleepSecs * 1000000ULL);

    Serial.flush();
    delay(20);
    esp_deep_sleep_start();
}
