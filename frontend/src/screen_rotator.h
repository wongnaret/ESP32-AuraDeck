/**
 * @file screen_rotator.h
 * @brief Smart non-distracting auto-rotation manager for ESP32 AuraDeck screens.
 *
 * Manages automatic screen rotation with:
 *   - Configurable rotation interval (default 120s)
 *   - Manual interaction idle pause on KEY / BOOT press (default 300s)
 *   - Bitmask of pages enabled for auto-rotation (manual KEY still visits all 8 pages)
 *   - Automatic skipping of Screen 5 (Spotify) when not playing
 *   - NVS persistence via ESP32 Preferences for offline/reboot resilience
 */

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>

class ScreenRotator {
public:
    ScreenRotator();

    /**
     * @brief Loads persisted rotation settings from NVS and initializes timers.
     */
    void begin();

    /**
     * @brief Applies new config received via MQTT `display_config` and saves to NVS.
     */
    void applyConfig(JsonVariantConst data);

    /**
     * @brief Records manual button interaction (KEY or BOOT), pausing auto-rotation
     *        for `m_idlePauseSecs` so the screen never flips away while reading/interacting.
     */
    void notifyUserInteraction();

    /**
     * @brief Non-blocking poll in main loop().
     * @return Next page index (0..totalPages-1) if rotation should happen now, or -1 otherwise.
     */
    int tick(uint32_t now, int currentPage, int totalPages, bool isPairingMode, bool isSpotifyPlaying);

    bool isEnabled() const { return m_enabled; }
    uint32_t getIntervalSecs() const { return m_intervalSecs; }
    uint32_t getIdlePauseSecs() const { return m_idlePauseSecs; }

    bool isMeetingAlertEnabled() const { return m_meetingAlertEnabled; }
    uint16_t getMeetingAlertLeadMins() const { return m_meetingAlertLeadMins; }

private:
    void saveToNvs();
    int findNextEligiblePage(int currentPage, int totalPages, bool isSpotifyPlaying) const;

    Preferences m_prefs;
    bool     m_enabled             = true;
    uint32_t m_intervalSecs        = 120;  // 2 minutes default
    uint32_t m_idlePauseSecs       = 300;  // 5 minutes pause after manual KEY/BOOT
    uint8_t  m_pagesMask           = 0xFF; // All 8 pages (0..7)
    bool     m_skipIdleSpotify     = true;
    bool     m_meetingAlertEnabled = true;
    uint16_t m_meetingAlertLeadMins = 10;

    uint32_t m_lastRotateMs        = 0;
    uint32_t m_lastInteractionMs   = 0;
    bool     m_hasManualInteraction = false;
};
