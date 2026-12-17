# AuraDeck API & Pub-Sub Documentation

This document describes all local REST endpoints, OAuth2 flows, and MQTT pub-sub payload schemas used to synchronize data between the Raspberry Pi backend and the ESP32-S3 frontend screen.

---

## 🔌 Local REST API Endpoints

### 0. Public Web & OAuth Branding Pages

#### `GET /privacy` & `GET /terms`
Publicly accessible (no login required) Privacy Policy and Terms of Service pages styled with the AuraDeck theme, suitable for Google OAuth Consent Screen branding URLs.

---

### 1. Multi-Profile Session Management

#### `GET /api/profiles`
Lists the active user's profile (restricted to the logged-in user).
*   **Request Cookies:** `active_profile_id`
*   **Response (`200 OK`):**
    ```json
    [
      { "id": "john_gmail_com", "name": "John Doe" }
    ]
    ```

#### `POST /api/profiles` [DEPRECATED]
Disabled. Manual profile creation is forbidden. Profiles are auto-provisioned upon Google Sign-In.
*   **Response (`403 Forbidden`):**
    ```json
    { "detail": "Manual profile creation is disabled. Use Google Login to auto-provision profiles." }
    ```

#### `DELETE /api/profiles/{profile_id}`
Deletes the profile's tokens and configurations, and unpairs any screens. Requires the `active_profile_id` cookie to match `{profile_id}`.
*   **Request Cookies:** `active_profile_id`
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Successfully deleted profile john_gmail_com"
    }
    ```
*   **Error Response (`403 Forbidden`):** If the session cookie does not match `{profile_id}`.

#### `GET /api/profiles/{profile_id}/config`
Retrieves a profile's current safe configuration (secrets are omitted or represented as boolean states).
*   **Response (`200 OK`):**
    ```json
    {
      "profile_name": "Office Studio",
      "ga_property_id": "453120000",
      "google_client_id": "your-client-id.apps.googleusercontent.com",
      "google_client_secret_configured": true,
      "google_redirect_uri": "http://localhost:8000/google/callback",
      "active_task_lists": ["@default", "list_work_items"],
      "active_calendars": ["primary", "th.th#holiday@group.v.calendar.google.com"],
      "google_sa_configured": true
    }
    ```

#### `POST /api/profiles/{profile_id}/config`
Updates configuration settings for a profile. Triggers instant calendar/tasks MQTT sync when `active_calendars` or `active_task_lists` is updated.
*   **Request Body (`application/json`):**
    ```json
    {
      "ga_property_id": "453120000",
      "active_task_lists": ["@default", "list_work_items"],
      "active_calendars": ["primary", "th.th#holiday@group.v.calendar.google.com"]
    }
    ```
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Profile configuration updated successfully."
    }
    ```

#### `GET /api/profiles/{profile_id}/google-calendars`
Lists all non-hidden Google Calendars (Primary, Shared, Subscribed) accessible via the profile's OAuth token.
*   **Background Sync & OAuth Resilience:** `get_google_calendar_and_tasks()` tracks independent `calendar_ok` and `todos_ok` flags, reloads/refreshes tokens on 401 for both Calendar and Tasks, and skips publishing retained MQTT updates when an API call or token refresh fails so last-known-good data stays on the ESP32. Re-authentication via `/callback/google` preserves an existing `refresh_token` if omitted by Google and immediately schedules a forced Calendar/Tasks sync so the ESP32 updates without waiting for the 15-minute polling interval; if `refresh_google_token()` receives `400 invalid_grant`, check that the Google Cloud OAuth Consent Screen is published to **Production** (apps in **Testing** mode expire refresh tokens every 7 days).
*   **Response (`200 OK`):**
    ```json
    [
      { "id": "user@gmail.com", "summary": "Personal", "primary": true, "backgroundColor": "#039be5", "accessRole": "owner" },
      { "id": "th.th#holiday@group.v.calendar.google.com", "summary": "Holidays in Thailand", "primary": false, "backgroundColor": "#0b8043", "accessRole": "reader" }
    ]
    ```

#### `GET /api/v1/profile/rotation` & `POST /api/v1/profile/rotation`
Retrieves or updates the ESP32 Screen Auto-Rotate configuration and immediately publishes the full retained `display_config` (including `quiet_hours` and `meeting_alert`) to `auradeck/device/{mac}/display_config` (and `auradeck/display_config` for the default profile).
*   **Payload (`application/json`):**
    ```json
    {
      "enabled": true,
      "interval_secs": 120,
      "idle_pause_secs": 300,
      "pages": [0, 1, 2, 3, 4, 5, 6, 7],
      "skip_idle_spotify": true
    }
    ```

#### `GET /api/v1/profile/display-features` & `POST /api/v1/profile/display-features`
Retrieves or updates **Quiet Hours (ESP32 Deep Sleep)** and **Pre-Meeting Calendar Alert** settings, publishing the merged `display_config` payload via retained MQTT.
*   **Payload (`application/json`):**
    ```json
    {
      "quiet_hours": {
        "enabled": false,
        "start": "22:00",
        "end": "07:00",
        "wake_idle_mins": 15,
        "message": "Quiet Hours"
      },
      "meeting_alert": {
        "enabled": true,
        "lead_mins": 10
      }
    }
    ```

#### `GET /api/v1/health/integrations`
Returns live integration health status (`ok`, `warning`, `error`, `unconfigured`) for `mqtt`, `google`, `spotify`, `ga4`, `gcp`, and `antigravity`. Whenever status changes, the backend also publishes a compact summary (`{"overall", "error_count", "warning_count", "failed"}`) to `auradeck/device/{mac}/health` for the ESP32 header alert badge (`!`).
*   **Spotify Rate-Limit Resilience:** Background Spotify polling runs adaptively (**10s while playing / 30s while idle**), skips polling unused `default` profiles when paired devices exist, respects `429 Retry-After` globally across profiles (minimum 60s backoff without overwriting retained MQTT state), and appends `?additional_types=track,episode` for podcast support.
*   **Spotify Cover Preview Endpoints:** `GET /api/spotify/cover_original.jpg` (240×240 color JPEG), `GET /api/spotify/cover.png` (80×80 1-bit Floyd-Steinberg dithered PNG), `GET /api/spotify/cover.bmp`, and `GET /api/spotify/now-playing` (cached metadata + `cover_hash`) all resolve the active session profile via `?profile_id=` or `active_profile_id` cookie with `Cache-Control: no-store`.

#### `POST /api/profiles/{profile_id}/upload-secrets`
Accepts a JSON upload of OAuth client secrets or legacy single-project Service Account credentials.
*   **Query Parameters:** `type` (Supported options: `oauth`, `service_account`)
*   **Request Form File:** `file` (the JSON file)
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Service Account key file uploaded and installed successfully."
    }
    ```

#### `GET /api/profiles/{profile_id}/gcp-projects`
Lists all multi-project Service Account keys configured under the profile's dedicated storage directory.
*   **Response (`200 OK`):**
    ```json
    [
      {
        "project_id": "client-prod-billing",
        "client_email": "billing-reader@client-prod-billing.iam.gserviceaccount.com"
      },
      {
        "project_id": "internal-auradeck-dev",
        "client_email": "auradeck-sa@internal-auradeck-dev.iam.gserviceaccount.com"
      }
    ]
    ```

#### `POST /api/profiles/{profile_id}/gcp-projects/upload`
Uploads and installs a new Service Account JSON key, extracting its native `project_id` and locking it to `{project_id}.json` in the profile workspace folder.
*   **Request Form File:** `file` (the service account JSON key file)
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "project_id": "internal-auradeck-dev",
      "message": "Successfully added GCP Project 'internal-auradeck-dev' with Service Account."
    }
    ```

#### `DELETE /api/profiles/{profile_id}/gcp-projects/{project_id}`
Removes a specific GCP project service account key from the profile's workspace directory.
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Successfully removed GCP Project 'internal-auradeck-dev'."
    }
    ```
---

### 2. Unified Google Login & OAuth2 Redirection Endpoints

#### `GET /google/login`
Redirects the user's web browser to the Google Consent screen to login or grant additional scopes.
*   **Query Parameters (Optional):** `profile_id` (fallback is `"login_session"`)
*   **If `profile_id` is `"login_session"`:** Requests openid identity scopes (`openid`, `email`, `profile`) in addition to integration scopes (`calendar.readonly`, `tasks.readonly`).

#### `GET /google/callback?code={code}&state={state}`
Processes the authorization code returned by Google.
*   **If `state == "login_session"`:**
    *   Exchanges the authorization code.
    *   Queries Google's Userinfo API to verify their email address.
    *   Sanitizes the email to obtain the `profile_id` (e.g., `john_gmail_com`).
    *   Auto-provisions the directory `/backend/tokens/profiles/john_gmail_com/` and safe default configurations if they don't exist.
    *   Sets the `active_profile_id=john_gmail_com` cookie.
    *   Redirects the user directly to the home dashboard `/`.
*   **If `state == {profile_id}`:**
    *   Integrates calendar/tasks credentials for that specific profile directory, persisting `google_tokens.json`.

---

#### `GET /spotify/login?profile_id={profile_id}`
Redirects the user's web browser to the Spotify Account login screen to authorize player metadata access. Passes `profile_id` as the state parameter.

#### `GET /spotify/callback?code={code}&state={profile_id}`
Processes the authorization code returned by Spotify, performs the authorization code exchange, and persists the credentials in `backend/tokens/profiles/{profile_id}/spotify_tokens.json`.

---

### 3. TV-Style Device Screen Pairing Flow

#### `GET /api/pairing/request?mac={mac}`
Generates a temporary unique 6-digit PIN code for an unconfigured ESP32 screen booting up.
*   **Response (`200 OK`):**
    ```json
    {
      "pin": "645902",
      "expires_in_secs": 300
    }
    ```

#### `POST /api/pairing/verify`
Pairs a temporary PIN entered by the user in the Web Interface with their currently active profile session.
*   **Request Body (`application/json`):**
    ```json
    {
      "pin": "645902",
      "profile_id": "profile_office_studio"
    }
    ```
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Device paired successfully!",
      "mac": "84:F3:EB:C9:4A:E1"
    }
    ```

#### `GET /api/pairing/status?mac={mac}`
Queries if the device is currently paired.
*   **Response (`200 OK`):**
    ```json
    {
      "paired": true,
      "profile_id": "profile_office_studio"
    }
    ```

#### `GET /api/pairing/list`
Lists all screens currently paired with the user's active profile session.
*   **Response (`200 OK`):**
    ```json
    [
      { "mac": "84:F3:EB:C9:4A:E1", "paired_at": "2026-07-22T14:35:00Z" }
    ]
    ```

---

### 4. Local Access Point Configuration (Host nmcli)

#### `GET /api/ap/status`
Queries the active state of the AuraDeck Hotspot AP, client count, and default IP.
*   **Response (`200 OK`):**
    ```json
    {
      "status": "Active",
      "ssid": "AuraDeck_Hotspot",
      "password": "AuraDeck1234",
      "gateway": "10.42.0.1",
      "clients_connected": 2,
      "is_mock": false
    }
    ```

#### `POST /api/ap/restart`
Triggers an asynchronous toggle of NetworkManager's Hotspot (down and back up) to resolve supplicant or driver timeout issues.
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "AuraDeck AP Hotspot restarted successfully."
    }
    ```

---

### 5. Stock Watchlist & Search Endpoints

#### `GET /api/v1/stocks/search?q={query}`
Searches Yahoo Finance tickers using ticker symbol or company name with autocomplete support.
*   **Query Parameters:** `q` (e.g., `CPALL`, `NVDA`, `BTC`)
*   **Response (`200 OK`):**
    ```json
    [
      {
        "symbol": "CPALL.BK",
        "name": "CP ALL PUBLIC COMPANY LIMITED",
        "exchange": "SET",
        "type": "TH_STOCK"
      },
      {
        "symbol": "CPALL-F.BK",
        "name": "CP ALL PUBLIC COMPANY LIMITED",
        "exchange": "SET",
        "type": "TH_STOCK"
      }
    ]
    ```

#### `GET /api/v1/stocks/watchlist?profile_id={profile_id}`
Gets live prices and metadata for all configured stocks in the specified profile's watchlist.
*   **Query Parameters:** `profile_id` (default `"default"`)
*   **Response (`200 OK`):**
    ```json
    {
      "profile_id": "default",
      "items": [
        {
          "symbol": "CPALL",
          "raw_symbol": "CPALL.BK",
          "name": "CP ALL PUBLIC COMPANY LIMITED",
          "price": 58.25,
          "change": 0.5,
          "change_pct": 0.87,
          "type": "TH_STOCK"
        },
        {
          "symbol": "BTC",
          "raw_symbol": "BTC-USD",
          "name": "Bitcoin USD",
          "price": 64230.1,
          "change": 1200.0,
          "change_pct": 1.9,
          "type": "CRYPTO"
        }
      ]
    }
    ```

#### `POST /api/v1/stocks/watchlist`
Adds a new stock symbol to the specified profile's watchlist.
*   **Request Body:**
    ```json
    {
      "symbol": "CPALL.BK",
      "name": "CP ALL PUBLIC COMPANY LIMITED",
      "profile_id": "default"
    }
    ```
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Added CPALL.BK to watchlist."
    }
    ```

#### `DELETE /api/v1/stocks/watchlist?symbol={symbol}&profile_id={profile_id}`
Removes a stock from the specified profile's watchlist.
*   **Query Parameters:** `symbol`, `profile_id`
*   **Response (`200 OK`):**
    ```json
    {
      "status": "success",
      "message": "Removed CPALL.BK from watchlist."
    }
    ```

#### `GET /api/v1/stocks/debug?publish={bool}&profile_id={profile_id}`
Diagnostic endpoint — fetches fresh prices from all data sources and reports MQTT connection status. Optionally republishes to all relevant MQTT topics.
*   **Query Parameters:** `publish` (default `false`), `profile_id` (default `"default"`)
*   **Response (`200 OK`):**
    ```json
    {
      "mqtt_connected": true,
      "profile_id": "default",
      "watchlist_configured": false,
      "watchlist_items": null,
      "default_prices": [
        { "symbol": "GOLD/TH", "price": 45000.0, "change_pct": 0.0, "type": "GOLD" },
        { "symbol": "CPALL", "price": 47.0, "change_pct": 1.08, "type": "TH_STOCK" },
        { "symbol": "BTC/USD", "price": 65000.0, "change_pct": 2.5, "type": "CRYPTO" },
        { "symbol": "GC", "price": 2350.0, "change_pct": 0.3, "type": "COMMODITY" }
      ],
      "profile_prices": [ "... same as default_prices if no custom watchlist ..." ]
    }
    ```
*   **Asset type values:** `GOLD` (Thai gold bar), `TH_STOCK` (SET-listed equity), `CRYPTO` (cryptocurrency), `COMMODITY` (futures like GC=F), `GLOBAL` (other international equities)

### 6. Google Analytics 4 (GA4) & GCP Billing Endpoints

#### `GET /api/v1/ga4?profile_id={profile_id}`
Fetches real-time 30-minute active users along with 7-day summary KPIs (active/new users, sessions, page views, average engagement duration, bounce rate), 7-day top cities, 7-day device breakdown, and 7-day daily page view trend from the GA4 Data API.
*   **Query Parameters:** `profile_id` (default `"default"`)
*   **Response (`200 OK`):**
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

#### `POST /api/v1/ga4/test`
Validates credentials and queries the GA4 Data API in real-time to confirm property access.
*   **Request Body (`application/json`):**
    ```json
    {
      "property_id": "453120000",
      "profile_id": "default"
    }
    ```
*   **Response (`200 OK`):**
    ```json
    {
      "success": true,
      "message": "Successfully connected to GA4 Property 453120000! Realtime Active Users: 34",
      "active_users_30m": 34
    }
    ```

#### `GET /api/v1/gcp/billing?profile_id={profile_id}`
Scans and aggregates multi-project GCP billing status, month-to-date costs, month-end forecasts, top 4 services breakdown, and 10-day daily spend arrays.
*   **Query Parameters:** `profile_id` (default `"default"`)
*   **Response (`200 OK`):**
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

---

## 📡 MQTT Topic Payload Schemas

To support multi-screen configurations, the backend publishes telemetry payloads targeting specific MAC addresses:

```
auradeck/device/{mac}/spotify
auradeck/device/{mac}/calendar
auradeck/device/{mac}/todos
auradeck/device/{mac}/stocks
auradeck/device/{mac}/ga4
auradeck/device/{mac}/gcp
auradeck/device/{mac}/antigravity
auradeck/device/{mac}/weather
```

All payloads published to local topics are formatted as high-density, flat JSON objects, optimized for minimal parsing overhead on the ESP32-S3 microcontroller.

> **📌 ESP32 Topic Normalization:** The ESP32 firmware (`network_manager.cpp`) automatically normalizes device-specific topics (`auradeck/device/{mac}/{service}`) into their generic form (`auradeck/{service}`) before dispatching to UI page modules. This means `ui_manager.dispatchData()` and all page `update_page_*()` functions remain agnostic to whether the device is paired or running in generic dev mode.

### 1. Spotify Now Playing (`auradeck/device/{mac}/spotify`)
Contains playback tracking metrics.
```json
{
  "is_playing": true,
  "title": "เพลงรักในสายลม",
  "artist": "วงดนตรีสากล",
  "progress_ms": 128000,
  "duration_ms": 240000
}
```
| Field | Type | Description |
|-------|------|-------------|
| `is_playing` | bool | Whether Spotify is actively streaming |
| `title` | string | Track name (from Spotify API `item.name`) |
| `artist` | string | Comma-separated artist names |
| `progress_ms` | int | Playback progress in **milliseconds** |
| `duration_ms` | int | Total track duration in **milliseconds** |

> **ESP32 Handling:** `page_spotify.cpp` reads `title` (with `track` as legacy fallback) and converts `progress_ms`/`duration_ms` from milliseconds to seconds for UI display.

### 2. Calendar Agenda (`auradeck/device/{mac}/calendar`)
Combines current-month upcoming event day markers (`month_days_with_events`) with up to 15 chronological upcoming events (today onward) for the dual-card ESP32 calendar screen.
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

### 3. Google Tasks Checklist (`auradeck/device/{mac}/todos`)
Published as a **root JSON array** of task objects. When multiple Google Task lists are configured in the profile (`active_task_lists`), each task's `title` includes a `[List Name]` prefix for contextual visibility.
```json
[
  { "id": "task_abc123", "title": "[Work] ตรวจทาน Pull Request #42", "completed": false },
  { "id": "task_def456", "title": "[Shopping] ซื้อของเข้าบ้าน", "completed": false },
  { "id": "task_ghi789", "title": "Deploy hotfix to production", "completed": false }
]
```
| Field | Type | Description |
|-------|------|-------------|
| `id` | string | Google Tasks internal task ID |
| `title` | string | Task text, prefixed with `[List Name]` when from a non-default list |
| `completed` | bool | Always `false` (completed tasks are filtered server-side) |

> **ESP32 Handling:** `page_todos.cpp` supports both root-array (from device topics) and wrapped `{"todos": [...]}` (from generic topics) formats for backward compatibility. Renders up to **4 items**; remaining rows are cleared.

### 4. Multi-Asset Stocks & Commodities Watchlist (`auradeck/device/{mac}/stocks`)
Holds current prices, percentage change direction, and asset categories (Thai Equities, Gold bars, Cryptocurrencies).
```json
{
  "stocks": [
    { "symbol": "SET50", "price": 942.50, "change_percent": 1.33 },
    { "symbol": "CPALL.BK", "price": 57.25, "change_percent": -0.45 },
    { "symbol": "GOLD", "price": 41200.00, "change_percent": 0.24 },
    { "symbol": "BTC-THB", "price": 2350000.00, "change_percent": 2.15 }
  ]
}
```

### 5. Antigravity Quota Usage (`auradeck/device/{mac}/antigravity` & `auradeck/antigravity`)
Monitors multi-model AI quotas, available AI credits, dynamic model allocations, and reset countdowns.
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

### 6. GCP Billing & Web Analytics (`auradeck/device/{mac}/analytics`)
Monitors overall multi-project MTD spending alongside GA4 real-time indicators.
```json
{
  "gcp_status": "OK",
  "ga4_active_users": 34,
  "gsc_clicks": 1420,
  "gsc_impressions": 28500,
  "gcp_billing": [
    { "project_name": "AuraDeck Dev", "cost_mtd": 12.50, "currency": "USD" },
    { "project_name": "Client Prod", "cost_mtd": 148.20, "currency": "USD" }
  ]
}
```

### 7. Weather & Rain Forecast (`auradeck/device/{mac}/weather`)
Contains weather location hierarchy, dual-language formatted dates, live outdoor temperature and condition, and a 6-hour precipitation forecast.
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
| Field | Type | Description |
|-------|------|-------------|
| `location_name` | string | Full display name of the selected location |
| `location_line1` | string | Line 1 location name (POI, Landmark, Suburb, or custom name) |
| `location_line2` | string | Line 2 location name (District, Province, City) |
| `date_en` | string | English formatted date (`Day, DD Month YYYY`) |
| `date_th` | string | Thai formatted date with Buddhist Era year +543 |
| `current_temp` | float | Current ambient outdoor temperature in °C |
| `current_condition` | string | Thai weather description (e.g. `มีเมฆมาก`, `ฝนตกปรอยๆ`) |
| `current_icon` | string | Weather icon key (`SUN`, `CLOUD`, `RAIN`, `DRIZZLE`, `STORM`, `FOG`) |
| `hourly` | array | 6-hour forecast slots with `time`, `condition`, `icon`, `rain_prob` (%), and `temp` (°C) |

> **ESP32 Handling:** `page_home.cpp` renders `location_line1` with `lv_font_prompt_16` and `location_line2` with `lv_font_prompt_12` (both using ThaiReshaper and circular marquee scrolling) on the top-left, dual-language dates on the top-right, SHTC3 indoor sensor and outdoor weather in Tier 2, and the 6-hour rain forecast strip in Tier 3.

---

## Antigravity REST & CLI Bridge Specification

### 1. `GET /api/v1/antigravity`
Retrieves normalized Antigravity quota limits, AI credits, and countdown timers. Immediately publishes to MQTT topic `auradeck/antigravity`.
* **Response (`200 OK`):**
  Unified multi-model JSON payload (as defined in Topic `auradeck/antigravity` above).

### 2. `POST /api/v1/antigravity`
Ingests Antigravity quota updates from the CLI statusline bridge (`cyberdeck_statusline.py`) or external webhook, atomically updates disk state, and broadcasts immediately over MQTT.
* **Request Body:**
  Accepts raw Antigravity CLI format (root `quota` dictionary, `credits`, `plan`) or normalized format.
* **Response (`200 OK`):**
  Returns the normalized payload persisted to disk and broadcast to MQTT.

### 3. Antigravity CLI Bridge (`cyberdeck_statusline.py`)
An ultra-fast (<50ms execution), zero-dependency Python 3 bridge that connects Antigravity CLI (`agy /statusline`) to AuraDeck.
* **Execution Contract:**
  * Reads JSON from `sys.stdin`.
  * Outputs strictly a single summary line to `sys.stdout` (plain text or ANSI colored).
  * Strict silence on errors: zero stdout tracebacks or logs on network/JSON failures.
* **Command Line Flags:**
  * `--debug-dump [PATH]`: Dumps verbatim stdin JSON to specified path or temporary file.
  * `--no-color`: Disables ANSI color escape sequences.
  * `--config PATH`: Specifies custom configuration JSON file.
* **Environment Variables:**
  * `CYBERDECK_DEBUG_DUMP`: Path to debug dump file.
  * `CYBERDECK_REST_URL`: Backend ingestion URL (default: `http://127.0.0.1:8000/api/v1/antigravity`).
  * `CYBERDECK_FILE_PATH`: Target local atomic JSON state path.
  * `CYBERDECK_MQTT_HOST` / `CYBERDECK_MQTT_PORT` / `CYBERDECK_MQTT_TOPIC`: MQTT broker configuration.
  * `CYBERDECK_NO_COLOR` or `NO_COLOR`: Disables ANSI output.


