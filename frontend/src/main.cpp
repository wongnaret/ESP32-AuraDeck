/**
 * @file main.cpp
 * @brief Application Entry Point & Core Loop for ESP32 AuraDeck.
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include "config.h"
#include "drivers/display_st7305.h"
#include "drivers/shtc3_sensor.h"
#include "drivers/rtc_pcf85063.h"
#include "drivers/key_button.h"
#include "network_manager.h"
#include "pairing_manager.h"
#include "screen_rotator.h"
#include "power_manager.h"
#include "ui/ui_manager.h"
#include "ui/pages/page_pairing.h"
#include "ui/pages/page_spotify.h"

// Instantiate Global Hardware Modules
PCF85063RTC        g_rtc;
ST7305Display      g_display;
SHTCSensor         g_sensor;
KeyButton          g_keyButton(PIN_KEY_BUTTON);   // Page navigation button (GPIO18)
KeyButton          g_bootButton(PIN_BOOT_BUTTON); // Context-aware Action button (GPIO0)
AuraNetworkManager g_network;
UIManager          g_ui;
PairingManager     g_pairing; ///< TV-style pairing manager
ScreenRotator      g_rotator; ///< Smart auto-rotation & meeting alert manager
PowerManager       g_power;   ///< Quiet Hours & Deep Sleep power manager
bool               g_isSpotifyPlaying = false; ///< Updated live by MQTT spotify handler

// Pre-Meeting Alert State
bool g_meetingAlertActive          = false;
char g_activeMeetingKey[128]       = { 0 };
char g_activeMeetingBanner[128]    = { 0 };
char g_dismissedMeetingKey[128]    = { 0 };

// In-Memory UI State Variables
int g_currentPageIndex = 0;
const int TOTAL_PAGES = 8; // 0=Home, 1=Antigravity, 2=Stocks, 3=Todos, 4=Calendar, 5=Spotify, 6=GA4, 7=GCP
volatile bool g_pageChanged        = false; // Set in KEY ISR, handled safely in main loop
volatile bool g_actionTriggered    = false; // Set in BOOT ISR, handled safely in main loop
bool g_isPairingMode               = false; ///< true while showing pairing PIN screen
bool g_pairingCheckDone            = false; ///< pairing check runs once after first WiFi connect

uint32_t g_lastHeaderUpdateTime = 0;
uint32_t g_lastTimePrintTime    = 0;
uint32_t g_lastGa4CycleTime     = 0;
uint32_t g_lastGcpCycleTime     = 0;

// KEY Button ISR callback (Rotates active screen pages 0 -> 7)
void onPageCycleButtonPress() {
    g_currentPageIndex = (g_currentPageIndex + 1) % TOTAL_PAGES;
    g_pageChanged = true;
}

// BOOT Button ISR callback (Context-aware action: Project Cycle / Spotify Play-Pause / Sync)
void onActionButtonPress() {
    g_actionTriggered = true;
}

// C-linkage tick bridge for LVGL (resolves template linkage compiler error)
extern "C" uint32_t custom_tick_get(void) {
    return millis();
}

// Professional-grade I2C Bus Recovery Routine (restores bus if a slave locks SCL or SDA)
void recoverI2CBus() {
    Serial.println("🔄 Initiating active hardware I2C bus recovery sequence...");
    
    // 1. Release the bus lines by setting SCL as output and SDA as input with pullup
    pinMode(PIN_I2C_SCL, OUTPUT);
    pinMode(PIN_I2C_SDA, INPUT_PULLUP);
    delayMicroseconds(10);
    
    // 2. Clock out up to 16 cycles to force any stuck slave to release SDA
    bool released = false;
    for (int i = 0; i < 16; i++) {
        if (digitalRead(PIN_I2C_SDA) == HIGH) {
            Serial.printf("  I2C Line freed by slave after %d clock toggles.\n", i);
            released = true;
            break;
        }
        digitalWrite(PIN_I2C_SCL, LOW);
        delayMicroseconds(5);
        digitalWrite(PIN_I2C_SCL, HIGH);
        delayMicroseconds(5);
    }
    
    if (!released) {
        Serial.println("  ⚠️ Warning: I2C line did not release. Forcing STOP condition.");
    }
    
    // 3. Force a standard I2C STOP condition (SDA transitioning LOW->HIGH while SCL is HIGH)
    pinMode(PIN_I2C_SDA, OUTPUT);
    digitalWrite(PIN_I2C_SDA, LOW);
    delayMicroseconds(5);
    digitalWrite(PIN_I2C_SCL, HIGH);
    delayMicroseconds(5);
    digitalWrite(PIN_I2C_SDA, HIGH);
    delayMicroseconds(5);
    
    // 4. Return pins to standard digital inputs before letting TwoWire take over
    pinMode(PIN_I2C_SDA, INPUT_PULLUP);
    pinMode(PIN_I2C_SCL, INPUT_PULLUP);
    
    // 5. Reinitialize standard Wire interface
    Wire.end();
    delay(10);
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
    Serial.println("🔄 I2C Bus successfully re-initialized at 100kHz.");
}

void setup() {
    // 1. Initialize Serial Console for developer diagnostics
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n==========================================================");
    Serial.println("🌀 Welcome to ESP32-S3 AuraDeck Smart Terminal Core");
    Serial.println("==========================================================");

    // 1.1 Release any LCD GPIO holds from Deep Sleep and detect wake cause BEFORE display init
    esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
    bool wokenByButton = (wakeCause == ESP_SLEEP_WAKEUP_EXT0 || wakeCause == ESP_SLEEP_WAKEUP_EXT1);
    if (wakeCause != ESP_SLEEP_WAKEUP_UNDEFINED) {
        Serial.printf("🌅 Woke from Deep Sleep (cause=%d, button=%d)\n", (int)wakeCause, (int)wokenByButton);
    }
    g_power.begin(wokenByButton);

    // 2. Initialize Custom High-Performance ST7305 Display & LVGL UI Manager FIRST
    // This allows us to draw live progress and diagnostic reports directly on-screen
    if (g_display.begin()) {
        if (!g_ui.begin(&g_display)) {
            Serial.println("❌ Critical Error: Failed to start UI Manager!");
        }
    } else {
        Serial.println("❌ Critical Error: Failed to start ST7305 hardware display!");
    }

    g_ui.drawBootStatus("Initializing System Core...", 10);

    // 3. Stabilize Touch Panel reset to prevent shared I2C bus contention
    g_ui.drawBootStatus("Stabilizing Touch Panel...", 20);
    pinMode(PIN_TP_RESET, OUTPUT);
    digitalWrite(PIN_TP_RESET, HIGH);
    delay(50); // Small delay to let TP bootloader settle

    // 4. Initialize Shared I2C Bus (Standard 100kHz clock speed for maximum stability)
    g_ui.drawBootStatus("Configuring I2C Bus at 100kHz...", 35);
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
    Serial.println("🔌 Shared I2C bus initialized at 100kHz.");

    // 4.1 Run I2C Scanner to verify bus integrity and list all hardware addresses
    g_ui.drawBootStatus("Scanning I2C Hardware Bus...", 45);
    Serial.println("🔍 Debug: Scanning I2C bus for physical devices...");
    for (byte address = 1; address < 127; address++) {
        Wire.beginTransmission(address);
        byte error = Wire.endTransmission();
        if (error == 0) {
            Serial.printf("  Found I2C device at address: 0x%02X\n", address);
        } else if (error == 4) {
            Serial.printf("  Error (unknown) at address: 0x%02X\n", address);
        }
    }
    Serial.println("🔍 Debug: I2C scan complete.");

    // 5. Initialize Physical Hardware RTC Clock
    g_ui.drawBootStatus("Initializing PCF85063 RTC...", 60);
    g_rtc.begin(Wire);

    // 6. Initialize SHTC3 Environmental Sensor
    g_ui.drawBootStatus("Initializing SHTC3 Sensor...", 75);
    g_sensor.begin(Wire);

    // 7. Initialize Side Navigation (KEY) and Action (BOOT) Buttons
    g_ui.drawBootStatus("Configuring Interrupt Keys...", 85);
    g_keyButton.begin(onPageCycleButtonPress);
    g_bootButton.begin(onActionButtonPress);

    // 8. Initialize Battery ADC pin once (avoid re-init every loop iteration)
    pinMode(PIN_BAT_ADC, INPUT);
    analogSetPinAttenuation(PIN_BAT_ADC, ADC_11db);
    Serial.printf("🔋 Battery ADC configured on GPIO%d (11dB attenuation, divider=%.1f).\n", PIN_BAT_ADC, BAT_ADC_DIVIDER);

    // 9. Start Network Services (Wi-Fi, NTP auto-sync, MQTT subscribers)
    g_ui.drawBootStatus("Connecting to Local Hotspot...", 95);
    g_rotator.begin();
    g_network.begin(&g_rtc);

    // 10. Transition cleanly to Interactive Dashboard
    g_ui.drawBootStatus("Booting Dashboard...", 100);
    delay(500);
    g_ui.completeBoot();
    // Note: Pairing check is deferred to loop() after WiFi connects (timing-safe)
}

void loop() {
    uint32_t now = millis();

    // 1. Process network connections, NTP syncs, and MQTT subscriptions
    g_network.tick();

    // 2. Process physical key debounce polls (KEY = Page Cycle, BOOT = Action)
    g_keyButton.tick();
    g_bootButton.tick();

    // 3. Process safe thread/ISR boundary UI page rotations (only when NOT in pairing mode)
    if (g_pageChanged && !g_isPairingMode) {
        g_pageChanged = false;
        g_rotator.notifyUserInteraction();
        g_power.notifyUserInteraction();
        if (g_meetingAlertActive) {
            strncpy(g_dismissedMeetingKey, g_activeMeetingKey, sizeof(g_dismissedMeetingKey) - 1);
            g_dismissedMeetingKey[sizeof(g_dismissedMeetingKey) - 1] = '\0';
            g_meetingAlertActive = false;
            g_ui.setCalendarAlertBanner(nullptr);
        }
        g_lastGa4CycleTime = now;
        g_lastGcpCycleTime = now;
        Serial.printf("🔄 Screen Event: Active UI page rotated to Page [%d/%d].\n",
                      g_currentPageIndex + 1, TOTAL_PAGES);
        g_ui.showPage(g_currentPageIndex);
        g_keyButton.clearPending();
    } else if (g_pageChanged && g_isPairingMode) {
        g_pageChanged = false; // Swallow button press during pairing
        Serial.println("⚠️ Button press ignored — device is in pairing mode.");
    }

    // 3a. Process Context-Aware Action Button (BOOT / GPIO0)
    if (g_actionTriggered && !g_isPairingMode) {
        g_actionTriggered = false;
        g_rotator.notifyUserInteraction();
        g_power.notifyUserInteraction();
        if (g_meetingAlertActive && g_currentPageIndex == 4) {
            strncpy(g_dismissedMeetingKey, g_activeMeetingKey, sizeof(g_dismissedMeetingKey) - 1);
            g_dismissedMeetingKey[sizeof(g_dismissedMeetingKey) - 1] = '\0';
            g_meetingAlertActive = false;
            g_ui.setCalendarAlertBanner(nullptr);
            lv_refr_now(nullptr);
        }
        Serial.printf("⚡ Action Button (BOOT) triggered on Page %d\n", g_currentPageIndex);
        
        if (g_currentPageIndex == 4) {
            // Screen 4 (Calendar): Switch to next upcoming agenda page immediately
            g_ui.cycleCalendarPage();
        } else if (g_currentPageIndex == 6) {
            // Screen 6 (GA4): Switch to next property immediately
            g_ui.cycleGa4Property();
        } else if (g_currentPageIndex == 7) {
            // Screen 7 (GCP): Switch to next project immediately
            g_ui.cycleGcpProject();
        } else if (g_currentPageIndex == 5) {
            // Screen 5 (Spotify): Toggle Play/Pause playback
            g_network.publishCommand("auradeck/command/spotify/toggle", "{}");
        } else {
            // Other Screens (0..3): Request instant telemetry sync from backend
            const char* svc = "all";
            if (g_currentPageIndex == 0) svc = "weather";
            else if (g_currentPageIndex == 1) svc = "antigravity";
            else if (g_currentPageIndex == 2) svc = "stocks";
            else if (g_currentPageIndex == 3) svc = "todos";
            
            char cmdTopic[64];
            snprintf(cmdTopic, sizeof(cmdTopic), "auradeck/command/sync/%s", svc);
            g_network.publishCommand(cmdTopic, "{}");
        }
        g_bootButton.clearPending();
    } else if (g_actionTriggered && g_isPairingMode) {
        g_actionTriggered = false;
    }

    // 3a. DEFERRED PAIRING CHECK — runs exactly once after WiFi first connects.
    //     Cannot run in setup() because WiFi.begin() is async and not yet connected.
    //     Per Rule 3 (Graceful Degradation): backend unreachable → skip to dashboard.
    if (!g_pairingCheckDone && g_network.isConnected()) {
        g_pairingCheckDone = true;

        String mac     = WiFi.macAddress();
        String gateway = WiFi.gatewayIP().toString();

        Serial.printf("📺 [Pairing] First WiFi connect. MAC: %s | Gateway: %s\n",
                      mac.c_str(), gateway.c_str());
        g_pairing.init(gateway.c_str(), mac.c_str());

        bool paired = g_pairing.checkPaired();

        if (!paired) {
            char pin[8] = {0};
            bool pinOk = g_pairing.requestPin(pin, sizeof(pin));

            if (pinOk && pin[0] != '\0') {
                Serial.printf("📺 [Pairing] Device unpaired. Showing PIN screen: %s\n", pin);
                g_isPairingMode = true;
                g_ui.showPairingPage(pin, gateway.c_str());
            } else {
                Serial.println("⚠️ [Pairing] Backend unreachable for PIN. Staying on dashboard (offline mode).");
                g_isPairingMode = false;
            }
        } else {
            Serial.printf("✅ [Pairing] Already paired. Subscribing to device MQTT topics: %s\n", mac.c_str());
            g_network.subscribeDeviceTopics(mac.c_str());
            g_isPairingMode = false;
        }
    }

    // 3b. If in pairing mode: animate waiting dots + poll pairing status every 10s
    if (g_isPairingMode) {
        update_page_pairing_tick(); // Animate waiting... dots

        if (g_pairing.tick()) {
            // Newly paired! Subscribe to device-specific MAC topics and go to dashboard
            String mac = WiFi.macAddress();
            Serial.printf("🎉 Pairing successful! Switching to dashboard. MAC: %s\n", mac.c_str());
            g_network.subscribeDeviceTopics(mac.c_str());
            g_isPairingMode = false;
            g_ui.showDashboard();
        }
    }

    // 4. Process non-blocking LVGL animation & timer cycles
    g_ui.tick();

    // 5. Poll local sensor data and update Persistent Header & Active Clock every 1 second
    if (now - g_lastHeaderUpdateTime >= 1000) {
        g_lastHeaderUpdateTime = now;

        Serial.println("🔍 Debug: Polling SHTC3 environmental sensor...");
        float temperature = NAN;
        float humidity = NAN;
        bool shtc_success = g_sensor.read(temperature, humidity);
        Serial.printf("🔍 Debug: SHTC3 temperature=%.2f, humidity=%.2f (Success: %s)\n", 
                      temperature, humidity, shtc_success ? "Yes" : "No");

        if (!shtc_success) {
            Serial.println("❌ SHTC3 Poll Failed! Bus may be locked up. Attempting recovery...");
            recoverI2CBus();
            // Retry the read after bus recovery
            g_sensor.read(temperature, humidity);
        }

        Serial.println("🔍 Debug: Polling PCF85063 hardware RTC clock...");
        String currentTime = g_rtc.getFormattedTime();
        String currentDate = g_rtc.getFormattedDate();
        Serial.printf("🔍 Debug: RTC time=%s, date=%s\n", currentTime.c_str(), currentDate.c_str());
        
        bool isWifi = g_network.isConnected();
        bool isMqtt = g_network.isMqttConnected();

        // 5.1 Read Battery Voltage & Charging state via ADC GPIO4 (PIN_BAT_ADC)
        // Multi-sample ADC read for stability (16 samples averaged)
        uint32_t adcSum = 0;
        for (int i = 0; i < 16; i++) {
            adcSum += analogReadMilliVolts(PIN_BAT_ADC);
        }
        uint32_t raw_mv = adcSum / 16;
        // Apply voltage divider ratio from config.h (BAT_ADC_DIVIDER)
        float batVoltage = (raw_mv / 1000.0f) * BAT_ADC_DIVIDER;
        int batPercent = 100;
        bool isCharging = false;
        bool isUsbOnly = false;

        if (batVoltage < 1.0f) {
            // No battery detected — powered by USB only
            isUsbOnly = true;
        } else if (batVoltage >= 4.15f) {
            // Battery fully charged or charging at near-full voltage
            isCharging = true;
            batPercent = 100;
        } else {
            isCharging = false;
            isUsbOnly = false;
            float pct = ((batVoltage - 3.2f) / (4.15f - 3.2f)) * 100.0f;
            if (pct < 0.0f) pct = 0.0f;
            if (pct > 100.0f) pct = 100.0f;
            batPercent = (int)pct;
        }

        Serial.printf("🔋 Battery ADC: raw_mv=%lu (avg16), divider=%.1f, batV=%.3fV -> %s (%d%%)\n",
                      (unsigned long)raw_mv, BAT_ADC_DIVIDER, batVoltage,
                      isUsbOnly ? "USB_ONLY" : (isCharging ? "CHARGING" : "ON_BATTERY"),
                      batPercent);

        // Update top status bar with latest telemetry (WiFi + MQTT + Battery)
        g_ui.updateHeader(currentTime.c_str(), temperature, humidity, isWifi, isMqtt, batPercent, isCharging, isUsbOnly);

        // Update Spotify 1-second progress bar animation tick
        update_page_spotify_tick();

        // Format live dual-language dates from hardware RTC
        DateTime dt = g_rtc.now();
        static const char* EN_DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
        static const char* EN_MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
        static const char* TH_DAYS[] = {"วันอาทิตย์", "วันจันทร์", "วันอังคาร", "วันพุธ", "วันพฤหัสบดี", "วันศุกร์", "วันเสาร์"};
        static const char* TH_MONTHS[] = {"มกราคม", "กุมภาพันธ์", "มีนาคม", "เมษายน", "พฤษภาคม", "มิถุนายน", "กรกฎาคม", "สิงหาคม", "กันยายน", "ตุลาคม", "พฤศจิกายน", "ธันวาคม"};

        int wDay = dt.dayOfTheWeek() % 7;
        int mIdx = (dt.month() >= 1 && dt.month() <= 12) ? dt.month() - 1 : 0;
        int yearCE = dt.year();
        int yearBE = yearCE + 543;

        char dateEnBuf[128];
        snprintf(dateEnBuf, sizeof(dateEnBuf), "%s, %d %s %d", EN_DAYS[wDay], dt.day(), EN_MONTHS[mIdx], yearCE);

        char dateThBuf[128];
        snprintf(dateThBuf, sizeof(dateThBuf), "%sที่ %d %s %d", TH_DAYS[wDay], dt.day(), TH_MONTHS[mIdx], yearBE);

        // Forward local telemetry to active views (e.g. updating bold digital clock & real-time dates on Page 0 Home)
        DynamicJsonDocument telemetryDoc(512);
        telemetryDoc["time"] = currentTime.c_str();
        telemetryDoc["date"] = currentDate.c_str();
        telemetryDoc["date_en"] = dateEnBuf;
        telemetryDoc["date_th"] = dateThBuf;
        telemetryDoc["temp"] = temperature;
        telemetryDoc["humidity"] = humidity;

        g_ui.dispatchData("auradeck/home_telemetry", telemetryDoc.as<JsonVariantConst>());
    }

    // 6. Auto-cycle GA4 Multi-Properties every 15 seconds when active on Page 6
    if (g_currentPageIndex == 6 && (now - g_lastGa4CycleTime >= 15000)) {
        g_lastGa4CycleTime = now;
        g_ui.cycleGa4Property();
    }

    // 7. Auto-cycle GCP Multi-Projects every 15 seconds when active on Page 7
    if (g_currentPageIndex == 7 && (now - g_lastGcpCycleTime >= 15000)) {
        g_lastGcpCycleTime = now;
        g_ui.cycleGcpProject();
    }

    // 7a. Smart ambient Screen Auto-Rotate (paused while a Pre-Meeting Alert is active)
    //     Use fresh millis() so timestamps updated earlier in this loop() can never underflow.
    if (!g_meetingAlertActive) {
        uint32_t rotNow = millis();
        int nextAutoPage = g_rotator.tick(rotNow, g_currentPageIndex, TOTAL_PAGES, g_isPairingMode, g_isSpotifyPlaying);
        if (nextAutoPage >= 0 && nextAutoPage < TOTAL_PAGES) {
            g_currentPageIndex = nextAutoPage;
            g_lastGa4CycleTime = rotNow;
            g_lastGcpCycleTime = rotNow;
            Serial.printf("🔄 [Auto-Rotate] Advancing to Page [%d/%d]\n", g_currentPageIndex + 1, TOTAL_PAGES);
            g_ui.showPage(g_currentPageIndex);
        }
    }

    // 8. Periodic 10-second check: Pre-Meeting Alert, Quiet Hours Deep Sleep, & RTC diagnostics
    if (now - g_lastTimePrintTime >= 10000) {
        g_lastTimePrintTime = now;

        DateTime dt = g_rtc.now();
        String currentTime = g_rtc.getFormattedTime();
        String currentDate = g_rtc.getFormattedDate();
        
        Serial.printf("⏰ Hardware RTC Status: %s %s | WiFi Active: %s | Page: %d\n", 
                      currentDate.c_str(), currentTime.c_str(), 
                      g_network.isConnected() ? "YES" : "NO", g_currentPageIndex);

        // 8a. Pre-Meeting Calendar Alert check
        if (!g_isPairingMode && g_rotator.isMeetingAlertEnabled()) {
            char banner[128] = { 0 };
            char evKey[128]  = { 0 };
            bool hasUpcoming = g_ui.checkUpcomingMeeting(
                dt, g_rotator.getMeetingAlertLeadMins(),
                banner, sizeof(banner), evKey, sizeof(evKey)
            );
            if (hasUpcoming && strcmp(evKey, g_dismissedMeetingKey) != 0) {
                bool changed = (!g_meetingAlertActive ||
                                strcmp(evKey, g_activeMeetingKey) != 0 ||
                                strcmp(banner, g_activeMeetingBanner) != 0);
                if (changed) {
                    strncpy(g_activeMeetingKey, evKey, sizeof(g_activeMeetingKey) - 1);
                    g_activeMeetingKey[sizeof(g_activeMeetingKey) - 1] = '\0';
                    strncpy(g_activeMeetingBanner, banner, sizeof(g_activeMeetingBanner) - 1);
                    g_activeMeetingBanner[sizeof(g_activeMeetingBanner) - 1] = '\0';
                    g_meetingAlertActive = true;
                    g_ui.setCalendarAlertBanner(g_activeMeetingBanner);
                    if (g_currentPageIndex != 4) {
                        g_currentPageIndex = 4;
                        g_ui.showPage(4);
                    } else {
                        lv_refr_now(nullptr);
                    }
                    Serial.printf("🔔 [Meeting Alert] %s\n", g_activeMeetingBanner);
                }
            } else if (g_meetingAlertActive) {
                g_meetingAlertActive = false;
                g_activeMeetingKey[0] = '\0';
                g_activeMeetingBanner[0] = '\0';
                g_ui.setCalendarAlertBanner(nullptr);
                if (g_currentPageIndex == 4) {
                    lv_refr_now(nullptr);
                }
                Serial.println("🔔 [Meeting Alert] Cleared (meeting started or window passed).");
            }
        } else if (g_meetingAlertActive) {
            g_meetingAlertActive = false;
            g_ui.setCalendarAlertBanner(nullptr);
        }

        // 8b. Quiet Hours Deep Sleep check (use fresh millis() for accurate idle grace)
        uint32_t sleepSecs = 0;
        if (g_power.shouldEnterDeepSleep(dt, millis(), g_isPairingMode, sleepSecs)) {
            g_power.enterDeepSleep(g_display, g_ui, sleepSecs);
            // Execution halts here until timer or KEY button wakes the ESP32-S3
        }
    }

    // Yield control to background ESP32 Core tasks (prevents WDT resets)
    delay(1);
}
