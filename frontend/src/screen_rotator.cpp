/**
 * @file screen_rotator.cpp
 * @brief Implementation of smart auto-rotation manager for ESP32 AuraDeck screens.
 */

#include "screen_rotator.h"

static const char* NVS_NS = "auradeck_rot";
static const int SPOTIFY_PAGE_INDEX = 5;

ScreenRotator::ScreenRotator() {}

void ScreenRotator::begin() {
    m_prefs.begin(NVS_NS, true); // read-only
    m_enabled         = m_prefs.getBool("enabled", true);
    m_intervalSecs    = m_prefs.getUInt("interval", 120);
    m_idlePauseSecs   = m_prefs.getUInt("idle_pause", 300);
    m_pagesMask            = m_prefs.getUChar("pages_mask", 0xFF);
    m_skipIdleSpotify      = m_prefs.getBool("skip_spot", true);
    m_meetingAlertEnabled  = m_prefs.getBool("ma_enabled", true);
    m_meetingAlertLeadMins = m_prefs.getUShort("ma_lead", 10);
    m_prefs.end();

    // Clamp loaded values for safety
    if (m_intervalSecs < 15) m_intervalSecs = 15;
    if (m_intervalSecs > 3600) m_intervalSecs = 3600;
    if (m_idlePauseSecs > 3600) m_idlePauseSecs = 3600;
    if (m_meetingAlertLeadMins < 1) m_meetingAlertLeadMins = 1;
    if (m_meetingAlertLeadMins > 60) m_meetingAlertLeadMins = 60;

    m_lastRotateMs = millis();
    m_lastInteractionMs = 0;
    m_hasManualInteraction = false;

    Serial.printf("🔄 [Rotator] Loaded NVS config: enabled=%d, interval=%lus, idle_pause=%lus, mask=0x%02X, skip_idle_spotify=%d\n",
                  (int)m_enabled, (unsigned long)m_intervalSecs, (unsigned long)m_idlePauseSecs,
                  (unsigned int)m_pagesMask, (int)m_skipIdleSpotify);
}

void ScreenRotator::saveToNvs() {
    m_prefs.begin(NVS_NS, false); // read-write
    m_prefs.putBool("enabled", m_enabled);
    m_prefs.putUInt("interval", m_intervalSecs);
    m_prefs.putUInt("idle_pause", m_idlePauseSecs);
    m_prefs.putUChar("pages_mask", m_pagesMask);
    m_prefs.putBool("skip_spot", m_skipIdleSpotify);
    m_prefs.putBool("ma_enabled", m_meetingAlertEnabled);
    m_prefs.putUShort("ma_lead", m_meetingAlertLeadMins);
    m_prefs.end();
}

void ScreenRotator::applyConfig(JsonVariantConst data) {
    if (data.isNull()) return;

    if (data.containsKey("enabled")) {
        m_enabled = data["enabled"] | true;
    }
    if (data.containsKey("interval_secs")) {
        uint32_t v = data["interval_secs"] | 120;
        if (v < 15) v = 15;
        if (v > 3600) v = 3600;
        m_intervalSecs = v;
    }
    if (data.containsKey("idle_pause_secs")) {
        uint32_t v = data["idle_pause_secs"] | 300;
        if (v > 3600) v = 3600;
        m_idlePauseSecs = v;
    }
    if (data.containsKey("skip_idle_spotify")) {
        m_skipIdleSpotify = data["skip_idle_spotify"] | true;
    }
    if (data.containsKey("pages") && data["pages"].is<JsonArrayConst>()) {
        uint8_t mask = 0;
        JsonArrayConst arr = data["pages"].as<JsonArrayConst>();
        for (JsonVariantConst item : arr) {
            int p = item | -1;
            if (p >= 0 && p < 8) {
                mask |= (uint8_t)(1U << p);
            }
        }
        m_pagesMask = mask;
    }
    if (data.containsKey("meeting_alert") && data["meeting_alert"].is<JsonObjectConst>()) {
        JsonObjectConst ma = data["meeting_alert"].as<JsonObjectConst>();
        if (ma.containsKey("enabled")) {
            m_meetingAlertEnabled = ma["enabled"] | true;
        }
        if (ma.containsKey("lead_mins")) {
            int lm = ma["lead_mins"] | 10;
            if (lm < 1) lm = 1;
            if (lm > 60) lm = 60;
            m_meetingAlertLeadMins = (uint16_t)lm;
        }
    }

    saveToNvs();
    m_lastRotateMs = millis();

    Serial.printf("🔄 [Rotator] Applied & saved MQTT config: enabled=%d, interval=%lus, idle_pause=%lus, mask=0x%02X, skip_idle_spotify=%d\n",
                  (int)m_enabled, (unsigned long)m_intervalSecs, (unsigned long)m_idlePauseSecs,
                  (unsigned int)m_pagesMask, (int)m_skipIdleSpotify);
}

void ScreenRotator::notifyUserInteraction() {
    uint32_t now = millis();
    m_hasManualInteraction = true;
    m_lastInteractionMs = now;
    m_lastRotateMs = now;
}

int ScreenRotator::findNextEligiblePage(int currentPage, int totalPages, bool isSpotifyPlaying) const {
    if (totalPages <= 1 || m_pagesMask == 0) return -1;

    for (int step = 1; step <= totalPages; step++) {
        int cand = (currentPage + step) % totalPages;
        if (cand < 0 || cand >= 8) continue;
        if ((m_pagesMask & (uint8_t)(1U << cand)) == 0) continue;
        if (cand == SPOTIFY_PAGE_INDEX && m_skipIdleSpotify && !isSpotifyPlaying) continue;
        if (cand == currentPage) return -1; // Only current page is eligible; no flip needed
        return cand;
    }
    return -1;
}

int ScreenRotator::tick(uint32_t now, int currentPage, int totalPages, bool isPairingMode, bool isSpotifyPlaying) {
    if (!m_enabled || isPairingMode || m_pagesMask == 0) {
        return -1;
    }

    // 1. Respect manual idle pause after any KEY or BOOT press
    //    Signed diff guards against uint32_t underflow if `now` was captured earlier in the same loop()
    if (m_hasManualInteraction) {
        if ((int32_t)(now - m_lastInteractionMs) < 0) {
            return -1;
        }
        uint32_t pauseMs = m_idlePauseSecs * 1000UL;
        if (pauseMs > 0 && (uint32_t)(now - m_lastInteractionMs) < pauseMs) {
            return -1;
        }
        // Idle pause expired -> clear flag and advance immediately
        m_hasManualInteraction = false;
        int nextPage = findNextEligiblePage(currentPage, totalPages, isSpotifyPlaying);
        m_lastRotateMs = now;
        return nextPage;
    }

    // 2. Normal ambient auto-rotation interval
    if ((int32_t)(now - m_lastRotateMs) < 0) {
        return -1;
    }
    uint32_t intervalMs = m_intervalSecs * 1000UL;
    if ((uint32_t)(now - m_lastRotateMs) < intervalMs) {
        return -1;
    }

    m_lastRotateMs = now;
    return findNextEligiblePage(currentPage, totalPages, isSpotifyPlaying);
}
