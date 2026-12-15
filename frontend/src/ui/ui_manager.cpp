/**
 * @file ui_manager.cpp
 * @brief Coordinates the LVGL graphics library, page rotations, and top headers.
 */

#include "ui_manager.h"
#include "ui/thai_reshaper.h"
#include "ui/fonts/lv_font_prompt.h"
#include "ui/pages/page_home.h"
#include "ui/pages/page_antigravity.h"
#include "ui/pages/page_stocks.h"
#include "ui/pages/page_todos.h"
#include "ui/pages/page_calendar.h"
#include "ui/pages/page_spotify.h"
#include "ui/pages/page_ga4.h"
#include "ui/pages/page_gcp.h"
#include "ui/pages/page_pairing.h"

UIManager::UIManager() {}

UIManager::~UIManager() {
    if (m_lvBuffer1) free(m_lvBuffer1);
    // Free cached MQTT data documents
    for (int i = 0; i < AURADECK_SERVICE_COUNT; i++) {
        if (m_dataCache[i]) {
            delete m_dataCache[i];
            m_dataCache[i] = nullptr;
        }
    }
}

bool UIManager::begin(ST7305Display* display) {
    m_hardwareDisplay = display;

    // 1. Initialize LVGL Library Core
    lv_init();

    // 2. Allocate Display Draw Buffer in PSRAM (Rule 5: Memory Awareness)
#if defined(BOARD_HAS_PSRAM)
    m_lvBuffer1 = (lv_color_t*)ps_malloc(400 * 300 * sizeof(lv_color_t));
#else
    m_lvBuffer1 = (lv_color_t*)malloc(400 * 300 * sizeof(lv_color_t));
#endif

    if (!m_lvBuffer1) {
        Serial.println("❌ Error: Failed to allocate LVGL draw buffer!");
        return false;
    }

    lv_disp_draw_buf_init(&m_drawBuf, m_lvBuffer1, nullptr, 400 * 300);

    // 3. Register Display Driver with callback bridge
    lv_disp_drv_init(&m_dispDrv);
    m_dispDrv.draw_buf = &m_drawBuf;
    m_dispDrv.flush_cb = dispFlushCallback;
    m_dispDrv.hor_res = 400;
    m_dispDrv.ver_res = 300;
    m_dispDrv.user_data = m_hardwareDisplay; // Pass display pointer to static callback
    lv_disp_drv_register(&m_dispDrv);

    // 4. Draw Initial Splash / Boot Screen Status (Rule 3: Robust Display Fallbacks)
    drawBootStatus("Initializing System Services...", 10);

    Serial.println("✅ LVGL v8 Core and UI Manager initialized with early boot rendering.");
    return true;
}

void UIManager::drawBootStatus(const char* status, int progress_percent) {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_clean(scr); // Clean all previous bootscreen widgets to prevent overlaps

    // 1. Decorative Outer Border Frame
    lv_obj_t* border = lv_obj_create(scr);
    lv_obj_set_size(border, 380, 280);
    lv_obj_align(border, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_border_width(border, 2, 0);
    lv_obj_set_style_radius(border, 8, 0);
    lv_obj_set_style_pad_all(border, 15, 0);

    // 2. Main Title (Upper-Mid Centered)
    lv_obj_t* titleLabel = lv_label_create(border);
    lv_obj_set_style_text_font(titleLabel, &lv_font_montserrat_16, 0);
    lv_obj_align(titleLabel, LV_ALIGN_CENTER, 0, -45);
    lv_label_set_text(titleLabel, "AuraDeck Terminal Core");

    // Subtitle / Hardware Board Info
    lv_obj_t* subTitle = lv_label_create(border);
    lv_obj_set_style_text_font(subTitle, &lv_font_montserrat_12, 0);
    lv_obj_align(subTitle, LV_ALIGN_CENTER, 0, -22);
    lv_label_set_text(subTitle, "Waveshare ESP32-S3-RLCD-4.2");

    // 3. Status Action Description
    lv_obj_t* statusLabel = lv_label_create(border);
    lv_obj_set_style_text_font(statusLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(statusLabel, LV_ALIGN_CENTER, 0, 15);
    lv_label_set_text(statusLabel, status);

    // 4. Progress Bar Widget
    lv_obj_t* bar = lv_bar_create(border);
    lv_obj_set_size(bar, 240, 10);
    lv_obj_align(bar, LV_ALIGN_CENTER, 0, 42);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_radius(bar, 4, 0);
    lv_bar_set_value(bar, progress_percent, LV_ANIM_OFF);

    // 5. Version Info / Local Hotspot Mode footer
    lv_obj_t* footer = lv_label_create(border);
    lv_obj_set_style_text_font(footer, &lv_font_montserrat_12, 0);
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, 5);
    lv_label_set_text(footer, "v1.0.0 • AP Mode Active");

    // Force LVGL display refresh cycle immediately to flush to the screen
    lv_refr_now(nullptr);
}

void UIManager::completeBoot() {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_clean(scr); // Clean all bootscreen widgets

    // 1. Create Main Layout Containers
    // Create persistent top header panel (y=0 to y=25)
    m_topHeaderContainer = lv_obj_create(scr);
    lv_obj_set_pos(m_topHeaderContainer, 0, 0);
    lv_obj_set_size(m_topHeaderContainer, 400, 26);
    lv_obj_set_style_border_width(m_topHeaderContainer, 0, 0);
    lv_obj_set_style_radius(m_topHeaderContainer, 0, 0);
    lv_obj_set_style_pad_all(m_topHeaderContainer, 0, 0);

    // Create main viewport frame for active pages (y=26 to y=300)
    m_activePageContainer = lv_obj_create(scr);
    lv_obj_set_pos(m_activePageContainer, 0, 26);
    lv_obj_set_size(m_activePageContainer, 400, 274);
    lv_obj_set_style_border_width(m_activePageContainer, 0, 0);
    lv_obj_set_style_radius(m_activePageContainer, 0, 0);
    lv_obj_set_style_pad_all(m_activePageContainer, 0, 0);

    // 2. Setup persistent top status bar
    createPersistentHeader();

    // 3. Draw default Home Screen Page 0
    showPage(0);

    Serial.println("🎉 System Boot Sequence Complete. Transitioned to Interactive Dashboard.");
}

void UIManager::createPersistentHeader() {
    // WiFi status icon — leftmost element (x=5)
    m_headerWifiIconLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerWifiIconLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(m_headerWifiIconLabel, LV_ALIGN_LEFT_MID, 5, 0);
    lv_label_set_text(m_headerWifiIconLabel, LV_SYMBOL_WARNING); // shows until WiFi connects

    // MQTT broker dot indicator — just right of WiFi icon (x=22)
    m_headerMqttDotLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerMqttDotLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(m_headerMqttDotLabel, LV_ALIGN_LEFT_MID, 22, 0);
    lv_label_set_text(m_headerMqttDotLabel, "o"); // hollow = MQTT disconnected

    // Page title label — shifted right to avoid overlap with icons (x=38)
    m_headerTitleLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerTitleLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(m_headerTitleLabel, LV_ALIGN_LEFT_MID, 38, 0);
    lv_label_set_text(m_headerTitleLabel, "AuraDeck");

    // Integration Health Warning Badge — hidden unless an external API reports an error
    m_headerHealthAlertLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerHealthAlertLabel, &lv_font_montserrat_12, 0);
    lv_obj_set_style_bg_color(m_headerHealthAlertLabel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(m_headerHealthAlertLabel, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(m_headerHealthAlertLabel, lv_color_white(), 0);
    lv_obj_set_style_radius(m_headerHealthAlertLabel, 3, 0);
    lv_obj_set_style_pad_hor(m_headerHealthAlertLabel, 4, 0);
    lv_obj_set_style_pad_ver(m_headerHealthAlertLabel, 1, 0);
    lv_obj_align(m_headerHealthAlertLabel, LV_ALIGN_RIGHT_MID, -184, 0);
    lv_label_set_text(m_headerHealthAlertLabel, "!");
    if (!m_hasIntegrationError) {
        lv_obj_add_flag(m_headerHealthAlertLabel, LV_OBJ_FLAG_HIDDEN);
    }

    // Temperature — right side (x=-135)
    m_headerSensorLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerSensorLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(m_headerSensorLabel, LV_ALIGN_RIGHT_MID, -135, 0);
    lv_label_set_text(m_headerSensorLabel, "25.0" "\xC2\xB0" "C");

    // Battery Status & Percentage — right side (x=-55)
    m_headerBatteryLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerBatteryLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(m_headerBatteryLabel, LV_ALIGN_RIGHT_MID, -55, 0);
    lv_label_set_text(m_headerBatteryLabel, LV_SYMBOL_CHARGE " 100%");

    // Clock — rightmost element (x=-5)
    m_headerTimeLabel = lv_label_create(m_topHeaderContainer);
    lv_obj_set_style_text_font(m_headerTimeLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(m_headerTimeLabel, LV_ALIGN_RIGHT_MID, -5, 0);
    lv_label_set_text(m_headerTimeLabel, "12:00");

    // Horizontal dividing rule at the bottom boundary of header
    lv_obj_t* line = lv_line_create(m_topHeaderContainer);
    static lv_point_t line_points[] = { {0, 25}, {400, 25} };
    lv_line_set_points(line, line_points, 2);
}

void UIManager::updateHeader(const char* time, float temp, float hum, bool wifiConnected, bool mqttConnected, int batPercent, bool isCharging, bool isUsbOnly) {
    if (m_headerTimeLabel && time) {
        lv_label_set_text(m_headerTimeLabel, time);
    }

    if (m_headerSensorLabel) {
        char buf[20];
        snprintf(buf, sizeof(buf), "%.1f" "\xC2\xB0" "C", temp);
        lv_label_set_text(m_headerSensorLabel, buf);
    }

    if (m_headerBatteryLabel) {
        char buf[32];
        if (isUsbOnly) {
            snprintf(buf, sizeof(buf), "🔌 USB");
        } else if (isCharging) {
            snprintf(buf, sizeof(buf), LV_SYMBOL_CHARGE " %d%%", batPercent);
        } else {
            const char* batIcon = LV_SYMBOL_BATTERY_FULL;
            if (batPercent >= 80) {
                batIcon = LV_SYMBOL_BATTERY_FULL;
            } else if (batPercent >= 55) {
                batIcon = LV_SYMBOL_BATTERY_3;
            } else if (batPercent >= 30) {
                batIcon = LV_SYMBOL_BATTERY_2;
            } else if (batPercent >= 10) {
                batIcon = LV_SYMBOL_BATTERY_1;
            } else {
                batIcon = LV_SYMBOL_BATTERY_EMPTY;
            }
            snprintf(buf, sizeof(buf), "%s %d%%", batIcon, batPercent);
        }
        lv_label_set_text(m_headerBatteryLabel, buf);
    }

    // WiFi icon: LV_SYMBOL_WIFI when connected, LV_SYMBOL_WARNING when offline
    if (m_headerWifiIconLabel) {
        lv_label_set_text(m_headerWifiIconLabel,
            wifiConnected ? LV_SYMBOL_WIFI : LV_SYMBOL_WARNING);
    }

    // MQTT dot: filled '*' when broker connected, hollow 'o' when disconnected
    if (m_headerMqttDotLabel) {
        lv_label_set_text(m_headerMqttDotLabel, mqttConnected ? "*" : "o");
    }
}

void UIManager::showPage(int pageIndex) {
    // Step 1: Destroy active page first to invalidate dangling static widget pointers.
    // This MUST happen before lv_obj_clean() frees the LVGL widget memory.
    switch (m_currentPageIndex) {
        case 0: destroy_page_home();        break;
        case 1: destroy_page_antigravity(); break;
        case 2: destroy_page_stocks();      break;
        case 3: destroy_page_todos();       break;
        case 4: destroy_page_calendar();    break;
        case 5: destroy_page_spotify();     break;
        case 6: destroy_page_ga4();         break;
        case 7: destroy_page_gcp();         break;
        default: break;
    }

    m_currentPageIndex = pageIndex;

    // Step 2: Clean up previous page widgets in active container (Rule 5: Memory Leak protection)
    lv_obj_clean(m_activePageContainer);

    // Step 3: Update active page name in top header left corner
    if (m_headerTitleLabel) {
        lv_label_set_text(m_headerTitleLabel, getPageName(pageIndex));
    }

    // Step 4: Build the newly activated screen using specific constructors
    switch (pageIndex) {
        case 0: create_page_home(m_activePageContainer);        break;
        case 1: create_page_antigravity(m_activePageContainer); break;
        case 2: create_page_stocks(m_activePageContainer);      break;
        case 3: create_page_todos(m_activePageContainer);       break;
        case 4: create_page_calendar(m_activePageContainer);    break;
        case 5: create_page_spotify(m_activePageContainer);     break;
        case 6: create_page_ga4(m_activePageContainer);         break;
        case 7: create_page_gcp(m_activePageContainer);         break;
        default: break;
    }

    // Force LVGL display refresh cycle
    lv_refr_now(nullptr);

    // Step 5: Replay any cached MQTT data to immediately populate the new page
    // This ensures pages show real data instead of stale placeholders when navigated to.
    replayCachedData(pageIndex);
}

void UIManager::cycleCalendarPage() {
    if (m_currentPageIndex == 4) {
        cycle_calendar_page();
        lv_refr_now(nullptr);
    }
}

void UIManager::cycleGa4Property() {
    if (m_currentPageIndex == 6) {
        cycle_ga4_property();
        lv_refr_now(nullptr);
    }
}

void UIManager::cycleGcpProject() {
    if (m_currentPageIndex == 7) {
        cycle_gcp_project();
        lv_refr_now(nullptr);
    }
}

// --- MQTT Data Cache Helpers ---

int UIManager::serviceTopicToIndex(const char* topic) {
    // Map normalized topic string to cache index
    if (strcmp(topic, "auradeck/spotify") == 0)       return 0;
    if (strcmp(topic, "auradeck/calendar") == 0)      return 1;
    if (strcmp(topic, "auradeck/todos") == 0)          return 2;
    if (strcmp(topic, "auradeck/stocks") == 0)         return 3;
    if (strcmp(topic, "auradeck/ga4") == 0) return 4;
    if (strcmp(topic, "auradeck/antigravity") == 0)    return 5;
    if (strcmp(topic, "auradeck/weather") == 0)        return 6;
    if (strcmp(topic, "auradeck/gcp") == 0)            return 7;
    return -1; // Unknown service or uncached local telemetry
}

void UIManager::replayCachedData(int pageIndex) {
    // Map page index → cache index and replay if data exists
    // Page indexes: 0=home, 1=antigravity, 2=stocks, 3=todos, 4=calendar, 5=spotify, 6=ga4, 7=gcp
    // Cache indexes: 0=spotify, 1=calendar, 2=todos, 3=stocks, 4=ga4, 5=antigravity, 6=home_telemetry/weather, 7=gcp
    int cacheIdx = -1;
    switch (pageIndex) {
        case 0: cacheIdx = 6; break; // home → home_telemetry / weather
        case 1: cacheIdx = 5; break; // antigravity
        case 2: cacheIdx = 3; break; // stocks
        case 3: cacheIdx = 2; break; // todos
        case 4: cacheIdx = 1; break; // calendar
        case 5: cacheIdx = 0; break; // spotify
        case 6: cacheIdx = 4; break; // ga4
        case 7: cacheIdx = 7; break; // gcp
        default: return;
    }

    if (cacheIdx >= 0 && m_dataCache[cacheIdx] != nullptr) {
        Serial.printf("📦 Replaying cached data for page %d (cache[%d])\n", pageIndex, cacheIdx);
        switch (pageIndex) {
            case 0: update_page_home(m_dataCache[cacheIdx]->as<JsonVariantConst>());        break;
            case 1: update_page_antigravity(m_dataCache[cacheIdx]->as<JsonVariantConst>()); break;
            case 2: update_page_stocks(m_dataCache[cacheIdx]->as<JsonVariantConst>());      break;
            case 3: update_page_todos(m_dataCache[cacheIdx]->as<JsonVariantConst>());       break;
            case 4: update_page_calendar(m_dataCache[cacheIdx]->as<JsonVariantConst>());    break;
            case 5: update_page_spotify(m_dataCache[cacheIdx]->as<JsonVariantConst>());     break;
            case 6: update_page_ga4(m_dataCache[cacheIdx]->as<JsonVariantConst>());         break;
            case 7: update_page_gcp(m_dataCache[cacheIdx]->as<JsonVariantConst>());         break;
            default: break;
        }
    }
}

void UIManager::dispatchData(const char* topic, JsonVariantConst data) {
    // 1. Cache the incoming data for page replay on navigation
    int cacheIdx = serviceTopicToIndex(topic);
    if (cacheIdx >= 0) {
        // Free previous cached document for this service
        if (m_dataCache[cacheIdx]) {
            delete m_dataCache[cacheIdx];
        }
        // Allocate a new document and deep-copy the incoming data
        m_dataCache[cacheIdx] = new DynamicJsonDocument(8192);
        m_dataCache[cacheIdx]->set(data);
    }

    // 2. Forward MQTT payload to individual pages to update live widgets
    //    (only effective if the page's widgets currently exist in memory)
    if (strcmp(topic, "auradeck/spotify") == 0) {
        update_page_spotify(data);
    } else if (strcmp(topic, "auradeck/home_telemetry") == 0 || strcmp(topic, "auradeck/weather") == 0) {
        update_page_home(data);
    } else if (strcmp(topic, "auradeck/calendar") == 0) {
        update_page_calendar(data);
    } else if (strcmp(topic, "auradeck/todos") == 0) {
        update_page_todos(data);
    } else if (strcmp(topic, "auradeck/stocks") == 0) {
        update_page_stocks(data);
    } else if (strcmp(topic, "auradeck/ga4") == 0) {
        update_page_ga4(data);
    } else if (strcmp(topic, "auradeck/gcp") == 0) {
        update_page_gcp(data);
    } else if (strcmp(topic, "auradeck/antigravity") == 0) {
        update_page_antigravity(data);
    }
}

void UIManager::tick() {
    // Non-blocking poll for LVGL timers
    lv_timer_handler();
}

// Static bridge routing callback
void UIManager::dispFlushCallback(lv_disp_drv_t* disp_drv, const lv_area_t* area, lv_color_t* color_p) {
    ST7305Display* hwDisp = (ST7305Display*)disp_drv->user_data;
    if (!hwDisp) return;

    int32_t x, y;
    for (y = area->y1; y <= area->y2; y++) {
        for (x = area->x1; x <= area->x2; x++) {
            // In monochrome format, active state is black (color_p->full == 0)
            bool is_black = (color_p->full == 0);
            hwDisp->drawPixel(x, y, is_black);
            color_p++;
        }
    }

    // If this is the final draw segment, commit full buffer flush to ST7305
    if (lv_disp_flush_is_last(disp_drv)) {
        hwDisp->flush();
    }

    lv_disp_flush_ready(disp_drv);
}

const char* UIManager::getPageName(int pageIndex) {
    switch (pageIndex) {
        case 0: return "AuraDeck Home";
        case 1: return "Antigravity AI";
        case 2: return "Market Quotes";
        case 3: return "Task Checklist";
        case 4: return "Google Calendar";
        case 5: return "Spotify Music";
        case 6: return "GA4 Analytics";
        case 7: return "GCP Cloud Billing";
        default: return "Dashboard";
    }
}

void UIManager::showPairingPage(const char* pin, const char* gatewayIp) {
    // Destroy any currently active dashboard page first
    switch (m_currentPageIndex) {
        case 0: destroy_page_home();        break;
        case 1: destroy_page_antigravity(); break;
        case 2: destroy_page_stocks();      break;
        case 3: destroy_page_todos();       break;
        case 4: destroy_page_calendar();    break;
        case 5: destroy_page_spotify();     break;
        case 6: destroy_page_ga4();         break;
        case 7: destroy_page_gcp();         break;
        default: break;
    }

    // Clean active page container and render pairing screen
    lv_obj_clean(m_activePageContainer);

    // Update header title to reflect setup state
    if (m_headerTitleLabel) {
        lv_label_set_text(m_headerTitleLabel, "Device Setup");
    }

    create_page_pairing(m_activePageContainer, pin, gatewayIp);
    lv_refr_now(nullptr);

    Serial.println("📺 Pairing Screen active. Waiting for user to enter PIN in Web UI...");
}

void UIManager::showDashboard() {
    // Destroy pairing page and transition to Home dashboard
    destroy_page_pairing();
    lv_obj_clean(m_activePageContainer);

    m_currentPageIndex = 0;

    if (m_headerTitleLabel) {
        lv_label_set_text(m_headerTitleLabel, getPageName(0));
    }

    create_page_home(m_activePageContainer);
    lv_refr_now(nullptr);

    // Replay any data cached during pairing flow
    replayCachedData(0);

    Serial.println("🎉 Pairing complete! Transitioned to interactive dashboard.");
}

void UIManager::setIntegrationAlert(bool hasError, int errorCount) {
    m_hasIntegrationError = hasError;
    m_integrationErrorCount = errorCount;
    if (!m_headerHealthAlertLabel) return;
    if (hasError && errorCount > 0) {
        char buf[12];
        if (errorCount > 1) {
            snprintf(buf, sizeof(buf), "!%d", errorCount);
        } else {
            snprintf(buf, sizeof(buf), "!");
        }
        lv_label_set_text(m_headerHealthAlertLabel, buf);
        lv_obj_clear_flag(m_headerHealthAlertLabel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(m_headerHealthAlertLabel, LV_OBJ_FLAG_HIDDEN);
    }
}

void UIManager::drawQuietSleepScreen(const char* message, const char* wakeTimeStr) {
    // Destroy active page cleanly before wiping screen for static sleep card
    switch (m_currentPageIndex) {
        case 0: destroy_page_home();        break;
        case 1: destroy_page_antigravity(); break;
        case 2: destroy_page_stocks();      break;
        case 3: destroy_page_todos();       break;
        case 4: destroy_page_calendar();    break;
        case 5: destroy_page_spotify();     break;
        case 6: destroy_page_ga4();         break;
        case 7: destroy_page_gcp();         break;
        default: break;
    }

    lv_obj_t* scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_white(), 0);

    // Outer subtle border frame matching boot aesthetic
    lv_obj_t* frame = lv_obj_create(scr);
    lv_obj_set_size(frame, 376, 276);
    lv_obj_align(frame, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(frame, lv_color_white(), 0);
    lv_obj_set_style_border_color(frame, lv_color_black(), 0);
    lv_obj_set_style_border_width(frame, 1, 0);
    lv_obj_set_style_radius(frame, 8, 0);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* brand = lv_label_create(frame);
    lv_obj_set_style_text_font(brand, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(brand, lv_color_black(), 0);
    lv_obj_align(brand, LV_ALIGN_TOP_MID, 0, 26);
    lv_label_set_text(brand, "A U R A D E C K");

    lv_obj_t* msgLbl = lv_label_create(frame);
    lv_obj_set_style_text_font(msgLbl, &lv_font_prompt_24, 0);
    lv_obj_set_style_text_color(msgLbl, lv_color_black(), 0);
    lv_obj_set_style_text_align(msgLbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(msgLbl, 340);
    lv_label_set_long_mode(msgLbl, LV_LABEL_LONG_WRAP);
    lv_obj_align(msgLbl, LV_ALIGN_CENTER, 0, -18);
    String reshapedMsg = ThaiReshaper::reshape((message && message[0]) ? message : "Quiet Hours");
    lv_label_set_text(msgLbl, reshapedMsg.c_str());

    // Thin horizontal separator
    lv_obj_t* sep = lv_obj_create(frame);
    lv_obj_set_size(sep, 160, 1);
    lv_obj_set_style_bg_color(sep, lv_color_black(), 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_set_style_pad_all(sep, 0, 0);
    lv_obj_align(sep, LV_ALIGN_CENTER, 0, 22);

    lv_obj_t* wakeLbl = lv_label_create(frame);
    lv_obj_set_style_text_font(wakeLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(wakeLbl, lv_color_black(), 0);
    lv_obj_align(wakeLbl, LV_ALIGN_CENTER, 0, 48);
    char wBuf[48];
    snprintf(wBuf, sizeof(wBuf), "Sleeping until %s", (wakeTimeStr && wakeTimeStr[0]) ? wakeTimeStr : "07:00");
    lv_label_set_text(wakeLbl, wBuf);

    lv_obj_t* hintLbl = lv_label_create(frame);
    lv_obj_set_style_text_font(hintLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hintLbl, lv_color_black(), 0);
    lv_obj_align(hintLbl, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_label_set_text(hintLbl, "Press KEY button to wake");
}

bool UIManager::checkUpcomingMeeting(const DateTime& rtcNow, int leadMins,
                                     char* outBanner, size_t bannerLen,
                                     char* outEventKey, size_t keyLen) {
    // Cache index 1 stores `auradeck/calendar`
    if (m_dataCache[1] == nullptr || rtcNow.year() < 2024 || leadMins <= 0) {
        return false;
    }

    JsonVariantConst cal = m_dataCache[1]->as<JsonVariantConst>();
    JsonArrayConst events = cal["events"].as<JsonArrayConst>();
    if (events.isNull() || events.size() == 0) {
        return false;
    }

    char todayIso[16];
    snprintf(todayIso, sizeof(todayIso), "%04d-%02d-%02d", rtcNow.year(), rtcNow.month(), rtcNow.day());
    int nowMins = rtcNow.hour() * 60 + rtcNow.minute();

    int bestMinsUntil = 9999;
    const char* bestTitle = nullptr;
    const char* bestTime = nullptr;
    const char* bestDate = nullptr;

    for (JsonObjectConst ev : events) {
        bool isAllDay = ev["is_all_day"] | false;
        if (isAllDay) continue;

        const char* evDate = ev["date"] | "";
        bool isToday = ev["is_today"] | false;
        if (evDate[0] != '\0') {
            if (strcmp(evDate, todayIso) != 0) continue;
        } else if (!isToday) {
            continue;
        }

        const char* timeStr = ev["time"] | "";
        int evH = -1, evM = -1;
        if (sscanf(timeStr, "%d:%d", &evH, &evM) != 2 || evH < 0 || evH > 23 || evM < 0 || evM > 59) {
            continue;
        }

        int minsUntil = (evH * 60 + evM) - nowMins;
        if (minsUntil >= 1 && minsUntil <= leadMins && minsUntil < bestMinsUntil) {
            bestMinsUntil = minsUntil;
            bestTitle = ev["title"] | "Meeting";
            bestTime = timeStr;
            bestDate = (evDate[0] != '\0') ? evDate : todayIso;
        }
    }

    if (bestTitle != nullptr) {
        snprintf(outBanner, bannerLen, "NEXT IN %dM: %s", bestMinsUntil, bestTitle);
        snprintf(outEventKey, keyLen, "%s|%s|%s", bestDate, bestTime, bestTitle);
        return true;
    }

    return false;
}

void UIManager::setCalendarAlertBanner(const char* bannerText) {
    set_calendar_meeting_alert(bannerText);
}

