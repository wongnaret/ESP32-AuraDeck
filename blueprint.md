# Blueprint: ESP32-S3 RLCD Smart Dashboard (Project Specification)

## 1. Project Overview & Architecture
This project is an ambient, low-power, reflective desk dashboard based on the **Waveshare ESP32-S3-RLCD-4.2** board. It uses a **Raspberry Pi** as the central backend server to process heavy logic, manage OAuth tokens, and aggregate third-party API data, serving a lightweight JSON payload to the ESP32.

### System Architecture

```

[ Third-Party Services ]
├── Antigravity API (5h & Weekly Credit Limits)
├── Stock API (Dynamic Watchlist configured on Server)
├── Google Tasks API (To-Do Items)
├── Google Calendar API (Upcoming Events)
├── Spotify Web API (Now Playing & Track Info)
└── Google APIs (GCP Status, GA4 Active Users, GSC Clicks/Impressions)
│
▼
┌───────────────────────────────────────────────────────────────┐
│                    Raspberry Pi (Backend)                     │
│  - FastAPI server & Mosquitto MQTT Broker                     │
│  - Custom background scrapers (Google, Spotify, Stocks, etc.) │
│  - Configures secure Local Wi-Fi Access Point (10.42.0.1)     │
└───────────────────────────────┬───────────────────────────────┘
│ JSON Over Local Wi-Fi / MQTT (Port 1883)
▼
┌───────────────────────────────────────────────────────────────┐
│               ESP32-S3 RLCD Terminal (Frontend)               │
│  - LVGL Engine (Resolution: 400x300 - Landscape Mode)         │
│  - Reads SHTC3 Sensor (Temp/Humidity) & NTP/RTC Clock Sync   │
│  - Physical 'KEY' button (GPIO18) cycles Screens (0 → 6)      │
└───────────────────────────────────────────────────────────────┘

```

---

## 2. Hardware & Environment Specifications
* **Target Board:** Waveshare ESP32-S3-RLCD-4.2 (ESP32-S3-WROOM-1-N16R8 with 16MB Flash and 8MB Octal PSRAM)
* **Display:** 4.2-inch Reflective LCD (RLCD), 400x300 Resolution (Landscape Mode)
* **Onboard Pins & Wire Configurations:**
  * **ST7305 RLCD Screen (SPI Interface):**
    * `PIN_LCD_SCL`   = GPIO11 (SPI Clock)
    * `PIN_LCD_SDA`   = GPIO12 (SPI MOSI)
    * `PIN_LCD_CS`    = GPIO40 (Chip Select)
    * `PIN_LCD_RS`    = GPIO5  (Register/Data Select)
    * `PIN_LCD_RESET` = GPIO41 (Hardware Reset)
  * **Onboard Sensors (Shared I2C Interface):**
    * `PIN_I2C_SDA`   = GPIO13
    * `PIN_I2C_SCL`   = GPIO14
  * **Touch Panel Bus Controller:**
    * `PIN_TP_INT`    = GPIO7
    * `PIN_TP_RESET`  = GPIO42 (Must be held HIGH to prevent a floating chip state from locking the shared I2C bus low!)
  * **Physical Buttons (Dual-Button Control Scheme):**
    * `PIN_KEY_BUTTON`  = GPIO18 (Active-LOW hardware interrupt: Rotates screens 0 → 7)
    * `PIN_BOOT_BUTTON` = GPIO0 (Active-LOW hardware interrupt: Context-Aware Action Button)
      * **Screen 6 (GA4) & Screen 7 (GCP):** Instantly switch to next property / project.
      * **Screen 5 (Spotify):** Toggle Play / Pause playback.
      * **Screens 0–4 (Home, AI, Stocks, Todos, Calendar):** Trigger instant telemetry data refresh.
    * `PIN_PWR_BUTTON`  = Hardware power latch MOSFET circuit (Power ON/OFF).
  * **Battery ADC Power Sense:**
    * `PIN_BAT_ADC`   = GPIO4 (Reads battery voltage via onboard voltage divider, configurable ratio `BAT_ADC_DIVIDER` in `config.h`)
* **Physical Hardware Modules Utilized:**
  * `ST7305`: Display controller with custom precomputed O(1) pixel LUT transpositions for landscape rendering.
  * `SHTC3`: Ambient Temperature & Humidity Sensor polled via raw non-clock-stretching TwoWire.
  * `PCF85063`: Hardware RTC for bulletproof local time-keeping during network disconnections.
* **Bus Stability & Resilience Configurations:**
  * **I2C Bus Optimization:** Running at standard 100kHz clock speed for maximum hardware signal integrity.
  * **Active Bus Self-Healing:** Automatic bus recovery routine that programmatically toggles SCL 16 times if a slave locks SDA, issues an I2C STOP, and restarts the TwoWire driver dynamically, ensuring 100% telemetry uptime.
* **On-Screen Startup Diagnostics:** Early boot visual splash page showing live startup milestone checklists and a progress bar directly on-screen before initiating backend MQTT/NTP sessions.
* **Graphics Framework:** LVGL v8.3.x (1-bit monochrome, custom PSRAM frame-buffer allocation)
* **Backend Stack:** Docker Containers (FastAPI & Eclipse Mosquitto MQTT Broker) running on Raspberry Pi.

---

## 3. UI Screen Specifications (Page 0 – Page 6)

### Persistent Header (Displayed across ALL pages)
* **Layout:** Top status bar (0 to 25px vertical slice, partitioned from view screen)
* **Elements:**
  * Page Title Name (Left aligned, dynamically reflects the current screen context)
  * Wi-Fi Connection Icon (Left aligned: `📶` when online, `⚠️` when offline)
  * MQTT Broker Dot Indicator (Left aligned: green dot when connected, red dot when disconnected)
  * Battery Status & Percentage (Right aligned: `🔌 USB` / `⚡ XX%` / `🔋 XX%` with tier icons)
  * SHTC3 Live Temperature (Right aligned: e.g. `26.5°C`)
  * Local Time (`HH:MM`) synced via NTP + RTC (Right aligned)
  * Bottom divider line rule (1px high-contrast stroke at y=25px)

---

### Page 0: Home (Weather Location, Dual-Language Date, Sensor & Rain Forecast)
* **Purpose:** Single-glance overview combining weather location details (POI, Suburb, District, Province), dual-language dates, indoor environmental telemetry, outdoor weather, and 6-hour rain forecast.
* **Layout Structure (3-Tier Layout):**
  * **Tier 1 (Top):**
    * **Weather Location (Left Column, x=15, w=140):**
      * **Line 1 (POI / Suburb / Landmark):** Text with `lv_font_prompt_16` and circular marquee scrolling (`LV_LABEL_LONG_SCROLL_CIRCULAR`).
      * **Line 2 (District / Province / City):** Text with `lv_font_prompt_12` and circular marquee scrolling (`LV_LABEL_LONG_SCROLL_CIRCULAR`).
    * **Dual-Language Dates (Right-aligned Column, x=-15, static):**
      * **English Date:** `dayofweek, day month year` (`Thursday, 27 August 2026`, `lv_font_montserrat_16`, right-aligned, static).
      * **Thai Date:** `วัน... ... พ.ศ. ....` (`พฤหัส 27 สิงหาคม 2569`, `lv_font_prompt_16` with `ThaiReshaper`, right-aligned, static).
  * **Tier 2 (Middle):**
    * **Indoor SHTC3 Card:** Displays live onboard ambient temperature and humidity (`26.5 °C | 55 %`).
    * **Outdoor Weather Card:** Displays live outdoor temperature and sky condition (`28.5 C | มีเมฆมาก`) along with graphical weather icon (`current_icon`, 24x24 monochrome icon).
  * **Tier 3 (Bottom):**
    * **6-Hour Hourly Rain Forecast Grid (370x144):** 6 horizontal columns displaying time (`18:00`), weather condition (`Rain`/`Cloud`), rain probability percentage (`80%`), and expected temperature (`28°`).

---

### Page 1: Antigravity Credit Limit & Multi-Model Quotas
* **Purpose:** Monitor AI model quotas, live countdown reset timers, and developer credit balances aligned with Antigravity's unified 2-group quota model (Gemini Models + Claude & GPT Models).
* **Layout Elements (400x274 Active Viewport — 3-Card Layout):**
  * **Card 1 (y: 6..42, 376x36): Plan & Credits Header:** Displays active Plan Name (e.g., `Plan: Google AI Pro`) and right-aligned AI credits balance (`--- AI Credits` when omitted by CLI, or numeric count).
  * **Card 2 (y: 50..142, 376x92): Gemini Models Quota Panel (`All Gemini 4 & 3.8`):** Unified quota pool covering Gemini 4 Neon, Carbon, Argon, Hydrogen, Orchestrator, and Gemini 3.8 Flash.
    * *5h Limit:* High-contrast 14px monochrome progress bar showing remaining quota percentage (`16px` font) and live reset countdown (e.g., `03h 56m` or `Full`).
    * *Weekly Limit:* 14px progress bar showing remaining weekly quota and refresh countdown (e.g., `6 days, 22 hours` or `Full`).
  * **Card 3 (y: 150..242, 376x92): Claude & GPT Models (`3P Models`) Panel:**
    * *5h Limit:* 14px progress bar showing third-party 5-hour quota and reset countdown.
    * *Weekly Limit:* 14px progress bar showing third-party weekly quota and reset countdown.
  * **Footer (y: 252..268): Action & Live Snapshot Age:** Bottom centered hint (`Updated Xm ago | BOOT: Sync`). Offline/unauthenticated status gracefully zeroes progress bars and displays `Check Antigravity CLI Login`.

---

### Page 2: Stock Watchlist (Multi-Asset Ticker)
* **Purpose:** Track selected equities, commodities, and digital assets.
* **Asset Support:**
  * **SET50 Index:** Thai stock market index (points and % change).
  * **CPALL.BK:** Local Stock quote with US Dollar / local currency conversion.
  * **GOLD:** Local Thai gold bar spot price (expressed in local Thai Baht `฿`).
  * **BTC-THB:** Real-time crypto conversion rate.
* **Layout Elements:**
  * Clean, non-overlapping multi-row list displaying: `Symbol`, `Price` (Current), `Prev` (Previous Close), and `% Change`.
  * Distinct trajectory direction glyphs (`▲ +` / `▼ -`) representing market momentum.

---

### Page 3: To-Do List (Google Tasks)
* **Purpose:** Display personal action items.
* **Source:** Google Tasks API (fetched via Raspberry Pi).
* **Layout Elements:**
  * Up to 4 vertical checklist items with standard `[ ]` markers.
  * Full support for Thai Unicode characters via the custom C++ ThaiReshaper.
  * Built-in `LV_LABEL_LONG_DOT` auto-truncation for longer task titles to prevent boundary overlaps.
* **Multi-List Support:** When multiple Google Task lists are configured in the profile, tasks from each list are prefixed with `[List Name]` in the title (e.g., `[ ] [Work] ตรวจทาน PR #42`) for contextual visibility.

---

### Page 4: Calendar (Monthly Grid & Upcoming Agendas)
* **Purpose:** Visual monthly calendar paired with paginated upcoming Google Calendar agendas (today onward, up to 15 merged & deduplicated events across all selected calendars).
* **Source:** Google Calendar API (`active_calendars`, defaulting to `["primary"]`, with hardware PCF85063 RTC fallback for offline monthly grid rendering).
* **Navigation:** Press `BOOT` (GPIO0) to paginate through remaining upcoming agendas (`+ X more | BOOT: Next`) and wrap back to Page 1.
* **Layout Structure (Dual-Card AuraDeck Theme, 400x274 Active Viewport):**
  * **Top Bar (`y: 4..24`):** Left English month/year (`NOV 2026`, `lv_font_montserrat_16`) + Right page/action indicator (`Page 1/2 | BOOT: Next`).
  * **Left Card (`x=10, y=28, 188x238`, 1px black border, radius=4):**
    * 7-column English weekday header (`Su Mo Tu We Th Fr Sa`) with subtle vertical Sunday column divider.
    * Today highlighted with an inverted black rounded pill (white text); today & upcoming event days in the current month marked with a black dot underneath.
  * **Right Card (`x=204, y=28, 186x238`, 1px black border, radius=4):**
    * Upcoming events grouped under English date headers (`Today - 24 Nov`, `Wed 25 Nov`) with thin horizontal dividers.
    * Timed events show `HH:MM Title`, all-day events show `Title` with crisp `4x4` bullet dots, using `lv_font_prompt_12` + `ThaiReshaper` with clean 2-line wrapping and ellipsis truncation.
    * Card footer displays remaining agenda count (`+ X more | BOOT: Next`).

---

### Page 5: Spotify Player & Live Synced Lyrics
* **Purpose:** Real-time media progress, playback control status, time-synced lyrics display, and hardware Play/Pause toggle via BOOT button.
* **Layout Structure:**
  * **Top Status Header:** Left-aligned `🎵 Spotify Player` (`lv_font_montserrat_16`) with Top-Right Status Pill Badge `[▶ PLAYING]` / `[⏸ PAUSED]`.
  * **Playback Control Box (80x80):** High-contrast widget replacing low-res album art with prominent `▶` (Play) or `⏸` (Pause) glyph (`lv_font_montserrat_24`) and bold status subtext (`"PLAYING"` / `"PAUSED"`).
  * **Track Title & Artist (Right of Box, 274px):** Smooth circular scrolling marquee with Prompt 24 bold font for track title and Prompt 16 for artist names.
  * **Linear Progress Bar:** Full playback visualizer showing elapsed vs total duration with left/right digital timestamps (`0:00` / `3:45`).
  * **Time-Synced Lyrics Container (368x72):** Positioned beneath the progress bar, displaying 2 dynamic lines:
    * **Current Lyric Line:** Bold, prominent 16px prompt font (`lv_font_prompt_16`) with ThaiReshaper support.
    * **Next Upcoming Lyric Line:** Secondary 16px prompt font (`lv_font_prompt_16`) previewing the next verse.
    * **Fallback Metadata:** Shows album name (`Album: ...`) if the track has no synced lyrics.
  * **Footer Action Hint:** Displays dynamic action prompt `🔘 Press BOOT to Pause` / `🔘 Press BOOT to Resume`.
  * **State Retention:** Retains song metadata, artist, progress position, and duration when paused. Only transitions to "Spotify Idle" when no active session exists.


---

### Page 6: Google Analytics 4 (GA4 Multi-Property Real-Time 30m & 7-Day Analytics)
* **Purpose:** Granular web traffic telemetry combining 30-minute real-time active users with 7-day KPIs, device breakdown, regional breakdown, and daily view trends across multiple GA4 properties.
* **Navigation:** Supports multiple configured GA4 properties with auto-cycling every 15s or manual switching via BOOT button (GPIO0).
* **Layout Structure (Dual-Zone):**
  * **Top Status Header:** Property Title and pagination index (`GA4 [1/2]: TrailHub`) with click/BOOT switch hint.
  * **Left Zone (232x238px):**
    * **Real-time Counter (30m):** Eye-catching active visitor counter (including `0` when idle, in bold `48px` Montserrat font) with subtitle `ACTIVE NOW (30M)`.
    * **3x2 7-Day Metrics Grid:** `7D Users`, `New Users`, `Sessions`, `Views`, `Avg Time`, and `Bounce`.
    * **Devices (7D):** Mobile / Desktop / Tablet horizontal progress bars with percentage and user counts (`%.1f%% (%d)`).
  * **Right Zone (138x238px):**
    * **Top Cities (7D):** List of top 5 cities over the past 7 days with user counts, featuring circular marquee scrolling for long city names.
    * **7D Views Trend:** 7-bar daily page views chart with an uncluttered L-shaped Y-axis (max, mid, and 0 labels).

---

### Page 7: GCP Multi-Project Cloud Billing & Daily Forecast
* **Purpose:** Full Billing Account overview (`All Billing`) plus per-project breakdown sub-pages, month-end linear forecast, top 4 services breakdown (net of Free Tier/promotional credits), and 10-day daily spend bar chart aligned to Google Cloud Billing's canonical `America/Los_Angeles` timezone & `invoice.month`.
* **Navigation:** Page 1 (`GCP [1/N]: All Billing`) displays the complete billing account total; pressing `BOOT` (GPIO0) cycles through individual projects inside the billing account sorted by MTD spend descending (`GCP [2/N]: TrailHub`, etc.).
* **Layout Structure (Dual-Zone, unified `8px` bottom margin — cards bottom at `y=266` matching Home/GA4/Calendar):**
  * **Top Status Header:** Scope/Project Title with ellipsis truncation and pagination index (`GCP [1/3]: All Billing`) plus dynamic `BOOT: Next` hint when multiple pages exist.
  * **Left Zone (`180x238`):**
    * **Month-to-Date Spend:** Prominent MTD amount with adaptive hero typography (`Montserrat 32` for `<= 8` chars like `5.13 THB` or `$12.50`; `Montserrat 24` fallback for longer amounts).
    * **Month-End Forecast:** Linear run-rate estimate (`Est. End: 12.44 THB`).
    * **Top 4 Services Breakdown:** Spacious 2-line items (Line 1: full service name in `Montserrat 12`; Line 2: exact currency spend + net percentage in `Montserrat 12`, e.g. `2.94 THB (57%)`), each paired with a `10x10` 1-bit monochrome texture legend swatch (`Solid Black` → `2×2 Checkerboard (50% DC-balanced)` → `45° Diagonal Hatch` → `Staggered 2×2 Stipple Dots`) matching the stacked bar chart (using 2×2 block patterns instead of 1×1 pixels to eliminate ST7305 RLCD inversion flicker). Unused slots are cleared and hidden when a project has fewer than 4 services.
  * **Right Zone (`188x238`):**
    * **14-Day Horizontal Stacked Daily Spend Bar Chart:** Rendered on a dynamically allocated `154x190` `lv_canvas` (freed on page exit) with newest day at top (`14` down to `01` along the Y-axis in `Montserrat 10`), an L-shaped Y/X axis, `Montserrat 10` X-axis cost scale labels (`0 / Mid / Max`) along the bottom, subtle vertical dotted 50%/100% guide lines, left-to-right stacked per-service segments (`daily_costs[].s`: Top 1..4 + Hollow White `Other`), crisp 1px borders, and adaptive decimal `Max:` header.

---

## 4. Server-to-ESP32 MQTT Payload Schema
The Raspberry Pi publishes structured, single-responsibility telemetry objects on specific MQTT topics. Below are the implemented JSON schemas:

> **Topic Isolation & Normalization:** Paired ESP32 devices restore their persisted MAC from NVS before subscribing and subscribe **only** to `auradeck/device/{mac}/{service}` for per-profile services (unsubscribing generic `auradeck/{service}` topics and ignoring non-device per-profile messages at runtime) plus global topics (`auradeck/time_sync`, `auradeck/antigravity`). Unpaired devices subscribe to generic `auradeck/{service}` topics. `network_manager.cpp` uses an **8 KB** `PubSubClient` buffer to accommodate large UTF-8 Calendar/GA4/GCP payloads and normalizes device-specific topics into generic `auradeck/{service}` form before dispatching to UI pages.

> **Smart Display Features & Power Management:**
> - **Timezone:** Docker services run with `TZ=Asia/Bangkok` (`tzdata` installed in `backend/Dockerfile`) for consistent local-day Calendar boundaries and logs.
> - **Integration Health Badge:** `health_tracker.py` tracks live per-service health (`MQTT`, `Google`, `Spotify`, `GA4`, `GCP`, `Antigravity`) for the Web Dashboard pill bar and publishes compact error counts to `auradeck/device/{mac}/health`, toggling an inverted `!` badge in the ESP32 persistent header when `error_count > 0`.
> - **Pre-Meeting Calendar Alert:** Evaluates cached non-all-day events today against hardware RTC; within `meeting_alert.lead_mins` (default 10m), auto-switches to Screen 4 Calendar with a full-width inverted black banner (`NEXT IN 8M: ...`), pauses Auto-Rotate, and dismisses cleanly on KEY/BOOT or meeting start.
> - **Quiet Hours + ESP32 Deep Sleep:** `power_manager.cpp` persists Quiet Hours (`start`/`end`, `wake_idle_mins`, static `message`) in NVS. Inside Quiet Hours, renders a static minimalist text screen, switches ST7305 to Low-Power Mode (`0x39`), holds LCD `RESET`/`CS` pins, shuts down Wi-Fi, and enters ESP32 Deep Sleep until scheduled wake time or single `KEY` (GPIO18) press (granting `wake_idle_mins` of active use before re-sleeping).

> **Data Cache Layer:** `ui_manager.cpp` maintains a per-service `DynamicJsonDocument` cache (`m_dataCache[]`). Every incoming MQTT payload is deep-copied into the cache before being forwarded to page `update_*()` functions. When the user navigates to a page via `showPage()`, the cached data is immediately replayed via `replayCachedData()` — ensuring pages always display the most recent backend data, even if it arrived while the user was viewing a different page. Legacy `auradeck/analytics` is intentionally excluded from `auradeck/ga4` routing so combined summary payloads cannot overwrite Screen 6 GA4 metrics.

### Topic: `auradeck/ga4`
```json
{
  "total_properties": 1,
  "properties": [
    {
      "property_id": "541653787",
      "property_name": "TrailHub",
      "is_demo": false,
      "active_users_30m": 0,
      "active_7d_users": "139",
      "new_users": "69",
      "sessions": "216",
      "page_views": "669",
      "avg_engagement_time": "2m 18s",
      "bounce_rate": "26.2%",
      "event_count": "2.1K",
      "top_cities": [
        { "city": "Bangkok", "active_users": 47 },
        { "city": "(not set)", "active_users": 17 },
        { "city": "Pattaya City", "active_users": 13 },
        { "city": "Surat Thani", "active_users": 6 },
        { "city": "Nakhon Ratchasima", "active_users": 5 }
      ],
      "devices": [
        { "device": "Mobile", "active_users": 73, "pct": 68.2 },
        { "device": "Desktop", "active_users": 33, "pct": 30.8 },
        { "device": "Tablet", "active_users": 1, "pct": 0.9 }
      ],
      "daily_trend": [68, 90, 80, 65, 102, 165, 82]
    }
  ]
}
```
> **ESP32 Handling:** `page_ga4.cpp` populates the 48px 30m counter (preserving `0`), 3x2 7-day KPI grid, 7-day device breakdown, 7-day top cities list with ThaiReshaper support, and 7-day daily page views mini bar chart, and supports cycling via `cycle_ga4_property()`.

### Topic: `auradeck/gcp`
```json
{
  "total_projects": 2,
  "projects": [
    {
      "project_id": "auradeck-prod",
      "project_name": "AuraDeck Prod",
      "currency": "THB",
      "cost_mtd": 14250.0,
      "forecast_end_of_month": 18500.0,
      "service_breakdown": [
        { "service": "Compute Engine", "cost": 6412.5, "pct": 45 },
        { "service": "BigQuery & AI", "cost": 3562.5, "pct": 25 },
        { "service": "Cloud Run / GKE", "cost": 2850.0, "pct": 20 },
        { "service": "Cloud Storage", "cost": 1425.0, "pct": 10 }
      ],
      "daily_costs": [
        { "date": "11/08", "cost": 420.0 },
        { "date": "12/08", "cost": 450.0 },
        { "date": "13/08", "cost": 480.0 },
        { "date": "14/08", "cost": 510.0 },
        { "date": "15/08", "cost": 490.0 },
        { "date": "16/08", "cost": 460.0 },
        { "date": "17/08", "cost": 530.0 },
        { "date": "18/08", "cost": 550.0 },
        { "date": "19/08", "cost": 520.0 },
        { "date": "20/08", "cost": 540.0 }
      ]
    }
  ]
}
```
> **ESP32 Handling:** `page_gcp.cpp` renders the active project data, renders the 10-bar daily spend chart, and supports project switching via `cycle_gcp_project()`.

### Topic: `auradeck/spotify`
```json
{
  "is_playing": true,
  "title": "เพลงรักในสายลม",
  "artist": "วงดนตรีสากล",
  "album": "บทเพลงแห่งความคิดถึง",
  "progress_ms": 128000,
  "duration_ms": 240000,
  "has_lyrics": true,
  "current_lyric": "อยากบอกให้เธอรู้ ว่าฉันรักเธอเท่าไหร่...",
  "next_lyric": "แม้เวลาจะหมุนเวียนเปลี่ยนไปนานแค่ไหน..."
}
```
> **ESP32 Handling:** `page_spotify.cpp` reads `title`, `artist`, `current_lyric`, and `next_lyric`, passes them through `ThaiReshaper::reshape()`, and renders the active + upcoming lyrics lines with local 1-second progress bar animation ticks.

### Topic: `auradeck/calendar`
```json
{
  "year": 2026,
  "month": 11,
  "today_day": 24,
  "month_days_with_events": [24, 25, 27],
  "events": [
    { "date": "2026-11-24", "date_label": "Tue 24 Nov", "time": "14:00", "is_all_day": false, "is_today": true, "title": "ประชุมทีมสถาปัตยกรรม" },
    { "date": "2026-11-25", "date_label": "Wed 25 Nov", "time": "All Day", "is_all_day": true, "is_today": false, "title": "ส่งรายงานประจำเดือน" }
  ]
}
```
> **ESP32 Handling:** `page_calendar.cpp` renders the current month grid using `year`/`month`/`today_day` (falling back to hardware `g_rtc.now()` offline), dots `month_days_with_events` (>= today), groups up to 15 upcoming events by date, and supports BOOT pagination via `cycle_calendar_page()`.

### Topic: `auradeck/todos`
Published as a **root JSON array** of task objects. Each item's `title` field may carry a `[List Name]` prefix when the profile has multiple Google Task lists configured.
```json
[
  { "id": "task_abc123", "title": "[Work] ตรวจทาน Pull Request #42", "completed": false },
  { "id": "task_def456", "title": "[Shopping] ซื้อของเข้าบ้าน", "completed": false }
]
```
> **ESP32 Handling:** `page_todos.cpp` supports both root-array format (from device-specific topics) and wrapped `{"todos": [...]}` format (from generic topics) for full backward compatibility. The `title` field is extracted directly, preserving the multi-list prefix as display context.

### Topic: `auradeck/stocks`
Published as a **root JSON array** of asset objects. The `type` field drives display formatting on the ESP32 (`GOLD` = Thai Baht, `TH_STOCK` = local equity, `CRYPTO`/`GLOBAL` = USD prefix).
```json
[
  { "symbol": "GOLD/TH", "raw_symbol": "GOLD/TH", "name": "Thai Gold Bar 96.5%", "price": 41200.0, "change_pct": 0.24, "type": "GOLD" },
  { "symbol": "CPALL",   "raw_symbol": "CPALL.BK", "name": "CP ALL Public Company Limited", "price": 57.25, "change_pct": 1.33, "type": "TH_STOCK" },
  { "symbol": "BTC/USD", "raw_symbol": "BTC-USD",  "name": "Bitcoin USD", "price": 64500.0, "change_pct": 2.15, "type": "CRYPTO" }
]
```
> **ESP32 Handling:** `page_stocks.cpp` detects root-array vs wrapped-object format. Asset formatting (currency symbol, decimal places) is driven by the `type` field. The `change_pct` field (backend native) is preferred over the legacy `change_percent` field.

### Topic: `auradeck/antigravity`
```json
{
  "status": "ok",
  "error_message": "",
  "plan": "Google AI Pro",
  "available_credits": 560,
  "ai_credits": 560,
  "gemini_models": {
    "five_hour_limit_percent": 69.0,
    "weekly_limit_percent": 62.0,
    "next_reset_5h": "03h 06m",
    "next_reset_weekly": "1 day, 1 hour",
    "reset_in_seconds_5h": 11160,
    "reset_in_seconds_weekly": 90000
  },
  "claude_gpt_models": {
    "five_hour_limit_percent": 100.0,
    "weekly_limit_percent": 100.0,
    "next_reset_5h": "Full",
    "next_reset_weekly": "Full",
    "reset_in_seconds_5h": 0,
    "reset_in_seconds_weekly": 0
  },
  "dynamic_models": [],
  "additional_models": {},
  "limit_5h": {
    "used": 31.0,
    "total": 100.0,
    "percentage": 31.0
  },
  "limit_weekly": {
    "used": 38.0,
    "total": 100.0,
    "percentage": 38.0
  },
  "next_reset": "03h 06m",
  "credit_hours_remaining": 560.0,
  "percent_quota_used": 31.0,
  "timestamp": 1794629369,
  "server_time": 1794629669
}
```
> **ESP32 Handling:** `page_antigravity.cpp` parses the multi-tier structure for Gemini, 3P, and dynamic models, and runs a 1-minute LVGL timer to tick reset countdowns and display snapshot age (`Updated Xm ago | BOOT: Sync`) using `timestamp` and `server_time` (respecting the Weekly > 0% guard before resetting 5h bars to `100%` / `Full`). If nested models are absent, it gracefully falls back to legacy flat fields (`credit_hours_remaining`, `percent_quota_used`, `limit_5h`). Unauthenticated or error states safely zero out all bars and render offline indicators without freezing.

### Topic: `auradeck/analytics`
```json
{
  "gcp_status": "OK",
  "ga4_active_users": 34,
  "gsc_clicks": 1420,
  "gsc_impressions": 28500,
  "gcp_billing": [
    { "project_name": "AuraDeck Dev", "cost_mtd": 12.50, "currency": "USD" },
    { "project_name": "Client Prod",  "cost_mtd": 148.20, "currency": "USD" }
  ]
}
```
> **ESP32 Handling:** `page_analytics.cpp` reads `ga4_active_users` (not `active_users`) and sums all `cost_mtd` values from the `gcp_billing` array to display a single total MTD figure.

### Topic: `auradeck/weather`
```json
{
  "location_name": "สยามพารากอน, ปทุมวัน, กรุงเทพมหานคร",
  "location_line1": "สยามพารากอน",
  "location_line2": "ปทุมวัน, กรุงเทพมหานคร",
  "date_en": "Thursday, 27 August 2026",
  "date_th": "พฤหัส 27 สิงหาคม 2569",
  "current_temp": 28.5,
  "current_condition": "มีเมฆมาก",
  "current_icon": "CLOUD",
  "hourly": [
    { "time": "18:00", "condition": "Drizzle", "icon": "DRIZZLE", "rain_prob": 80, "temp": 28.0 },
    { "time": "19:00", "condition": "Rain", "icon": "RAIN", "rain_prob": 85, "temp": 27.5 },
    { "time": "20:00", "condition": "Drizzle", "icon": "DRIZZLE", "rain_prob": 70, "temp": 27.0 },
    { "time": "21:00", "condition": "Cloudy", "icon": "CLOUD", "rain_prob": 30, "temp": 26.8 },
    { "time": "22:00", "condition": "Cloudy", "icon": "CLOUD", "rain_prob": 20, "temp": 26.5 },
    { "time": "23:00", "condition": "Clear", "icon": "SUN", "rain_prob": 10, "temp": 26.2 }
  ]
}
```
> **ESP32 Handling:** `page_home.cpp` updates the 2-tier location labels (Line 1 POI/Suburb and Line 2 District/Province with ThaiReshaper and circular marquee), dual-language dates, outdoor temperature/condition, and the 6-slot horizontal hourly rain probability forecast strip.

---

## 5. Special Graphics & Thai Character Handling (แก้ปัญหาสระลอย)

### The Stacking Vowel Challenge
Standard LVGL v8 lacks a complex text-shaping engine (like HarfBuzz). When rendering Thai UTF-8 scripts, combining characters—including upper/lower vowels (e.g., สระอุ, สระอู, สระอี) and tone marks (e.g., ไม้เอก, ไม้โท)—collide vertically, causing "สระลอย" (floating/overlapping glyphs).

### Reshaping and Font PUA Mapping Solution
To fix this, the ESP32-S3 client utilizes a custom **C++ ThaiReshaper** library:
1.  **UTF-8 to Unicode Conversion:** The reshaping engine intercepts Thai string payloads and decodes UTF-8 byte streams into 16-bit Unicode characters.
2.  **Glyph Rules Examination:** It inspects adjacent character types. If an upper vowel is followed by a tone mark, or if characters clash with tall-consonants (like ป, ฝ, ฟ), the engine swaps the standard Unicode code points with pre-compiled **Private Use Area (PUA) codes (`0xF700` to `0xF71F`)**.
3.  **Special Thai Font Asset:** These PUA code points map to specially shifted and vertically adjusted glyph versions baked into our legacy Thai font files, enabling pixel-perfect, overlapping-free multi-layer vowel stacking directly on the 1-bit screen.

---

## 6. AuraDeck 2.0 Secure Google Sign-In & Workspace Isolation

AuraDeck 2.0 introduces secure, multi-tenant workspace isolation gated by unified **Google OAuth Sign-In** using global server credentials, coupled with strict directory sandboxes and TV-style screen pairing.

### Unified Google Identity Gateway & Auto-Provisioning
*   **Zero Profile Leakage:** The landing page (`/login`) is a completely secure gate containing no public list or database leakage of existing users. 
*   **Identity Mapping:** Authenticating with Google triggers OAuth with `openid` and `email` scopes. On successful code exchange, the backend queries Google's Userinfo API to extract the user's email.
*   **Sanitized Sandbox Directory:** The verified email is slugified (e.g. `user@gmail.com` -> `user_gmail_com`) and maps to an isolated directory at `backend/tokens/profiles/{profile_id}/`. Initial workspace configurations are auto-provisioned upon first-time login.

### Deep Session Authorization Checks
*   **Cookie Session Tracking:** On successful authentication, the backend sets an `active_profile_id` cookie.
*   **Endpoint Isolation Guards:** Every endpoint matching `/api/profiles/{profile_id}/*` parses this cookie and validates that `active_profile_id == profile_id`. Unauthorized cross-workspace actions trigger a strict `403 Forbidden` response.
*   **Pairing Gating:** Users can only pair physically displayed screens (obtained via `GET /api/pairing/request`) to their active workspace session during the verification phase (`POST /api/pairing/verify`).

### TV-Style Wireless Screen Pairing Flow
When an unconfigured ESP32 screen boots up, it communicates with the Raspberry Pi to register its physical MAC address and obtain a temporary 6-digit numeric pairing PIN code.

1.  **PIN Allocation:** ESP32 requests a PIN via `GET /api/pairing/request?mac=...`.
2.  **Web Verification:** The user opens the secure AuraDeck Web Portal, enters the PIN, and pairs the physical screen with their logged profile (`POST /api/pairing/verify`).
3.  **Session Binding:** Once paired, the background schedulers retrieve API states per-profile and publish to device-specific MQTT channels: `auradeck/device/{mac}/{service}` (e.g. `auradeck/device/84:F3:EB:C9:4A:E1/spotify`).

### Container-to-Host D-Bus AP Communication
The FastAPI backend container mounts the host Raspberry Pi's system bus (`/var/run/dbus/system_bus_socket`) inside the Docker container environment and utilizes the native `network-manager` tool (`nmcli`) to safely toggle, query, and monitor the host's physical AuraDeck hotspot without security escalation.

---

## 7. Configurable Background Polling Intervals & Live Sync

AuraDeck allows users to customize background polling frequencies on a per-profile basis directly through the Web Control Center UI, balancing data freshness against API quotas and device power consumption.

### Polling Interval Schema (`settings.json` / `/api/v1/profile/intervals`)
```json
{
  "tasks_calendar_mins": 15,
  "stocks_mins": 5,
  "weather_mins": 30,
  "antigravity_mins": 1,
  "ga4_mins": 15,
  "gcp_mins": 30,
  "analytics_mins": 15,
  "time_sync_secs": 10
}
```

### Endpoints
* `GET /api/v1/profile/intervals`: Retrieves the configured polling intervals for the active profile (falling back to system defaults if unconfigured).
* `POST /api/v1/profile/intervals`: Updates interval settings, resets the scheduler countdown timers for that profile, and immediately triggers an **Instant Fetch & MQTT Push** to all paired ESP32 screens.

### Service Update Policies
* **Spotify:** Polled at a fixed 5-second interval for real-time now-playing tracking.
* **Google Tasks & Calendar:** Configurable from 1 min to 60 mins (Default: 15 mins).
* **Stocks & Crypto:** Configurable from 1 min to 60 mins (Default: 5 mins).
* **Antigravity AI:** Configurable from 1 min to 60 mins (Default: 1 min).
* **Cloud Analytics:** Configurable from 1 min to 60 mins (Default: 15 mins).
* **Hardware RTC Time Sync:** Broadcasts Thailand GMT+7 time every 10 seconds.

---

## 8. Web Control Center 3-Zone Architecture

The Web Control Center (`backend/app/templates/auth.html`) is structured into 3 distinct functional zones arranged in a responsive 2-column dashboard:

### Zone 1: 🔌 Connected Cloud Accounts & Analytics
* **Google Workspace OAuth:** Connects Google Calendar agendas and Google Tasks checklists.
* **Spotify Premium OAuth:** Connects Spotify playback metadata and 1-bit monochrome cover art pipeline.
* **Google Analytics 4 (GA4):** Dedicated card for GA4 Property ID configuration with real-time test connection endpoint (`POST /api/v1/ga4/test`) and independent save handler.
* **GCP Multi-Project Manager:** Drag & drop JSON upload for Service Account keys and project management for multi-tenant billing cost tracking.

### Zone 2: 🎨 Widget Content & Display Customization
* **Weather Location (แผนที่พยากรณ์อากาศ):** Interactive Leaflet Map with OpenStreetMap tiles, custom glowing Aura pin, Nominatim POI/ROI autocomplete search, and HTML5 GPS Geolocation locator with independent save and instant screen synchronization.
* **Stock & Asset Watchlist:** Yahoo Finance autocomplete search and watchlist management table for global/Thai stocks, crypto, and gold.
* **Spotify Monochrome Cover Preview:** Real-time Floyd-Steinberg 1-bit dithered album cover preview.
* **Selected Google Calendars:** Multi-calendar checklist (Primary, Shared, Subscribed) with calendar color dots and instant ESP32 sync.
* **Selected Google Task Lists:** Multi-list selection filter for tasks aggregation.

### Zone 3: 📺 Hardware, Network & Polling Intervals
* **Background Sync Intervals:** 6 independent frequency dropdown selectors with live instant-sync trigger.
* **Screen Auto-Rotate:** Configurable ambient screen rotation (default: every 2 mins, 5-minute manual idle pause after any `KEY`/`BOOT` press, per-page checklist `0..7`, and automatic skip of idle Spotify) pushed via retained MQTT (`auradeck/display_config`) and persisted in ESP32 NVS.
* **Pair AuraDeck Screen:** 6-digit TV-style screen pairing PIN manager.
* **AuraDeck Local Access Point:** Real-time host hotspot AP status and remote reboot control.

### Modular Frontend Directory Structure
The Web UI is decoupled into single-responsibility templates, stylesheets, and JavaScript modules:
```
backend/app/
├── static/
│   ├── css/
│   │   └── style.css            # Design tokens, glassmorphism, responsive grid, terminal
│   └── js/
│       ├── weather_map.js       # Leaflet map, POI/ROI search, GPS Geolocation
│       ├── stocks.js            # Stock watchlist CRUD & Yahoo Finance search
│       ├── gcp_manager.js       # GCP Service Account key uploader & project list
│       ├── device_pairing.js    # 6-Digit PIN pairing & AP Hotspot management
│       ├── sandbox.js           # API benchmark sync, MQTT publisher & terminal log
│       └── app.js               # Navigation tabs, status badges, intervals & lifecycle
└── templates/
    ├── auth.html                # Master entry template with Jinja2 includes
    ├── login.html               # Google Sign-in landing portal
    └── components/
        ├── zone_cloud.html      # Zone 1: Cloud accounts (Google, Spotify, GA4, GCP)
        ├── zone_widgets.html    # Zone 2: Widgets (Weather Map, Stocks, Artwork, Tasks)
        ├── zone_hardware.html   # Zone 3: Device (Intervals, Pairing PIN, Hotspot AP)
        └── sandbox_tab.html     # Tab 2: Developer Sandbox & Live MQTT Terminal
```

---

## 9. Project Documentation Index (Rule 1 Compliance)

The project documentation is organized into focused, modular manuals:
* **[README.md](./README.md):** Project overview, hardware bill of materials, quickstart summary, and end-to-end operational flow.
* **[docs/user_manual.md](./docs/user_manual.md):** Comprehensive End-User Manual (ภาษาไทย) covering initial device setup, Wi-Fi pairing, Google OAuth/Spotify, step-by-step GCP Service Account JSON key generation, GA4 Property ID retrieval, screen widgets configuration, and hardware navigation.
* **[docs/backend.md](./docs/backend.md):** Backend architecture, Docker cluster setup, Raspberry Pi Access Point configuration, automatic startup on reboot, and Developer Sandbox.
* **[docs/frontend.md](./docs/frontend.md):** ESP32-S3 firmware, PlatformIO compiler environment, ST7305 RLCD monochrome rendering, LVGL v8 optimizations, and Thai character reshaping.
* **[API.md](./API.md):** Complete REST API endpoints, JSON payload specifications, and MQTT topic contracts.
* **[blueprint.md](./blueprint.md):** Architecture specifications, hardware pinouts, screen layouts, and database/token schemas.