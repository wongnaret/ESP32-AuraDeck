/**
 * @file ui_manager.h
 * @brief Coordinates the LVGL graphics library, page rotations, and top headers.
 */

#pragma once

#include <lvgl.h>
#include <ArduinoJson.h>
#include <RTClib.h>
#include "drivers/display_st7305.h"

// Number of MQTT services that cache data for page replay
#define AURADECK_SERVICE_COUNT 8

class UIManager {
public:
    UIManager();
    ~UIManager();

    /**
     * @brief Hooks LVGL to the ST7305 hardware display and builds the default screen layout.
     * @param display Pointer to initialized physical display driver.
     * @return true if successful, false otherwise.
     */
    bool begin(ST7305Display* display);
    
    /**
     * @brief Renders the visual boot up sequence/diagnostics page on the screen.
     * @param status Description of current boot phase (e.g. "Connecting to Wi-Fi...")
     * @param progress_percent Value between 0 and 100
     */
    void drawBootStatus(const char* status, int progress_percent);

    /**
     * @brief Completes the boot sequence and transition to the full interactive dashboard page.
     */
    void completeBoot();

    /**
     * @brief Polled in the main loop to handle LVGL core rendering cycles.
     */
    void tick();

    /**
     * @brief Displays the screen corresponding to the given page index.
     * Automatically cleans up the previous screen to maintain free heap space.
     * @param pageIndex 0 (Home) to 7 (GCP Billing).
     */
    void showPage(int pageIndex);

    /**
     * @brief Cycles to the next upcoming agenda page when viewing Page 4 (Calendar).
     */
    void cycleCalendarPage();

    /**
     * @brief Cycles to the next GA4 property when viewing Page 6.
     */
    void cycleGa4Property();

    /**
     * @brief Cycles to the next GCP project when viewing Page 7.
     */
    void cycleGcpProject();

    /**
     * @brief Dispatches telemetry JSON payloads to the respective page view modules.
     * @param topic Target MQTT topic.
     * @param doc Parsed JSON document.
     */
    void dispatchData(const char* topic, JsonVariantConst data);

    /**
     * @brief Updates top header labels directly.
     * @param time formatted time string (e.g. "14:30")
     * @param temp live temperature float
     * @param hum live humidity float
     * @param wifiConnected wifi status boolean
     * @param mqttConnected mqtt broker connection status
     * @param batPercent battery charge percentage (0-100)
     * @param isCharging true if USB power/charging active
     * @param isUsbOnly true if powered by USB without 18650 battery
     */
    void updateHeader(const char* time, float temp, float hum, bool wifiConnected, bool mqttConnected, int batPercent = 100, bool isCharging = false, bool isUsbOnly = false);

    /**
     * @brief Transitions the display to the TV-style pairing PIN screen.
     * @param pin 6-digit PIN string (e.g. "645902")
     * @param gatewayIp Backend server IP (e.g. "10.42.0.1")
     */
    void showPairingPage(const char* pin, const char* gatewayIp);

    /**
     * @brief Shows or hides the compact integration health alert badge (!) in the persistent header.
     */
    void setIntegrationAlert(bool hasError, int errorCount = 0);

    /**
     * @brief Renders a minimalist static text screen prior to entering Quiet Hours Deep Sleep.
     */
    void drawQuietSleepScreen(const char* message, const char* wakeTimeStr);

    /**
     * @brief Checks cached Calendar events for a non-all-day meeting starting within `leadMins`.
     */
    bool checkUpcomingMeeting(const DateTime& rtcNow, int leadMins,
                              char* outBanner, size_t bannerLen,
                              char* outEventKey, size_t keyLen);

    /**
     * @brief Sets or clears the Pre-Meeting Alert banner on Screen 4 (Calendar).
     */
    void setCalendarAlertBanner(const char* bannerText);

    /**
     * @brief Transitions from pairing screen to the main interactive dashboard (Page 0).
     */
    void showDashboard();

private:
    ST7305Display* m_hardwareDisplay = nullptr;
    lv_disp_draw_buf_t m_drawBuf;
    lv_disp_drv_t m_dispDrv;
    lv_color_t* m_lvBuffer1 = nullptr;
    
    // Core layout parent pointers
    lv_obj_t* m_topHeaderContainer = nullptr;
    lv_obj_t* m_activePageContainer = nullptr;

    // Header labels
    lv_obj_t* m_headerTitleLabel    = nullptr;  ///< Page name (left side)
    lv_obj_t* m_headerTimeLabel     = nullptr;  ///< HH:MM clock (right side)
    lv_obj_t* m_headerSensorLabel   = nullptr;  ///< Temperature reading
    lv_obj_t* m_headerBatteryLabel  = nullptr;  ///< Battery status & percentage
    lv_obj_t* m_headerWifiIconLabel    = nullptr;  ///< WiFi symbol (LV_SYMBOL_WIFI)
    lv_obj_t* m_headerMqttDotLabel     = nullptr;  ///< MQTT broker dot indicator
    lv_obj_t* m_headerHealthAlertLabel = nullptr;  ///< Compact (!) badge when any backend integration errors
    bool      m_hasIntegrationError    = false;
    int       m_integrationErrorCount  = 0;

    int m_currentPageIndex = 0;

    // --- MQTT Data Cache (per-service) ---
    // Stores the last-received MQTT payload for each service so that when the
    // user navigates to a page, we can immediately replay the cached data to
    // populate widgets with real values instead of showing stale placeholders.
    // Index: 0=spotify, 1=calendar, 2=todos, 3=stocks, 4=analytics, 5=antigravity, 6=home_telemetry
    DynamicJsonDocument* m_dataCache[AURADECK_SERVICE_COUNT] = { nullptr };
    int serviceTopicToIndex(const char* topic);
    void replayCachedData(int pageIndex);

    // Custom LVGL flush callback bridge
    static void dispFlushCallback(lv_disp_drv_t* disp_drv, const lv_area_t* area, lv_color_t* color_p);
    
    void createPersistentHeader();
    const char* getPageName(int pageIndex);
};
