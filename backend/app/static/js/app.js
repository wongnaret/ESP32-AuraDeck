// =========================================================================
// AuraDeck Core App (Navigation, Config, Polling, Toast & Life-Cycle)
// =========================================================================

// Global Toast Display
function showToast(message, isSuccess = true) {
    const toast = document.getElementById('toast');
    const toastMsg = document.getElementById('toast-msg');
    if (!toast || !toastMsg) return;

    toastMsg.textContent = message;
    toast.style.background = isSuccess ? 'rgba(16, 185, 129, 0.95)' : 'rgba(239, 68, 68, 0.95)';
    toast.classList.add('show');
    setTimeout(() => {
        toast.classList.remove('show');
    }, 4000);
}

// Navigation Tabs
function switchTab(tabId, el) {
    document.querySelectorAll('.tab-content').forEach(t => t.classList.remove('active'));
    document.querySelectorAll('.nav-item').forEach(n => n.classList.remove('active'));
    
    const targetTab = document.getElementById(tabId);
    if (targetTab) targetTab.classList.add('active');
    if (el) el.classList.add('active');

    // Leaflet map needs recalculating dimensions when tab becomes visible
    if (tabId === 'integrations' && typeof g_weatherMap !== 'undefined' && g_weatherMap) {
        setTimeout(() => {
            g_weatherMap.invalidateSize();
        }, 200);
    }
}

// OAuth Authorize Trigger
function authorizeService(service) {
    window.location.href = `/auth/${service}`;
}

// Update Status Badges
function updateBadge(badgeId, btnId, isConnected) {
    const badge = document.getElementById(badgeId);
    const btn = document.getElementById(btnId);
    if (!badge || !btn) return;

    if (isConnected) {
        badge.className = "status-badge connected";
        badge.querySelector('.status-text').innerText = "Connected";
        btn.innerText = "Re-authorize Service";
        btn.className = "btn btn-secondary";
    } else {
        badge.className = "status-badge disconnected";
        badge.querySelector('.status-text').innerText = "Disconnected";
        btn.innerText = `Authorize ${btnId.includes('google') ? 'Google' : 'Spotify'}`;
        btn.className = "btn btn-primary";
    }
}

// Load Profile Configuration
async function loadProfileConfig() {
    try {
        const response = await fetch(`/api/profiles/${profileId}/config`);
        if (!response.ok) return;
        
        const data = await response.json();
        
        const profileLabel = document.getElementById('sidebar-profile-name');
        if (profileLabel) profileLabel.textContent = data.profile_name || profileId;
        
        // Prevent wiping user input while actively typing
        const gaInput = document.getElementById('ga-property-id');
        if (gaInput && document.activeElement !== gaInput) {
            gaInput.value = data.ga_property_id || '';
        }
        
        // Initialize weather map if first load
        const wLat = data.weather_lat !== undefined ? data.weather_lat : 13.7563;
        const wLon = data.weather_lon !== undefined ? data.weather_lon : 100.5018;
        const wLocName = data.weather_location_name || '';
        if (typeof initWeatherMap === 'function') {
            initWeatherMap(wLat, wLon, wLocName);
        }
        
        // Fetch dynamic active credential state
        const stateResponse = await fetch('/api/status');
        const stateData = await stateResponse.json();
        
        updateBadge('google-status', 'google-btn', stateData.google);
        updateBadge('spotify-status', 'spotify-btn', stateData.spotify);
        
        const calCard = document.getElementById('calendar-lists-card');
        const taskCard = document.getElementById('task-lists-card');
        if (stateData.google) {
            if (calCard) calCard.style.display = 'block';
            if (taskCard) taskCard.style.display = 'block';
            loadGoogleCalendars(data.active_calendars);
            loadGoogleTaskLists(data.active_task_lists);
        } else {
            if (calCard) calCard.style.display = 'none';
            if (taskCard) taskCard.style.display = 'none';
        }

        // Populate Polling Intervals dropdowns if present
        if (data.polling_intervals) {
            const pi = data.polling_intervals;
            const setVal = (id, val) => {
                const el = document.getElementById(id);
                if (el && val) el.value = val;
            };
            setVal('interval-tasks-calendar', pi.tasks_calendar_mins);
            setVal('interval-weather', pi.weather_mins);
            setVal('interval-stocks', pi.stocks_mins);
            setVal('interval-antigravity', pi.antigravity_mins);
            setVal('interval-ga4', pi.ga4_mins);
            setVal('interval-gcp', pi.gcp_mins);
        }

        // Populate Screen Auto-Rotate controls if present
        if (data.screen_rotation) {
            const sr = data.screen_rotation;
            const enEl = document.getElementById('rotation-enabled');
            const intEl = document.getElementById('rotation-interval-secs');
            const idleEl = document.getElementById('rotation-idle-pause-secs');
            const skipEl = document.getElementById('rotation-skip-spotify');
            if (enEl) enEl.checked = sr.enabled !== false;
            if (intEl && sr.interval_secs) intEl.value = String(sr.interval_secs);
            if (idleEl && sr.idle_pause_secs !== undefined) idleEl.value = String(sr.idle_pause_secs);
            if (skipEl) skipEl.checked = sr.skip_idle_spotify !== false;
            const activePages = Array.isArray(sr.pages) ? sr.pages : [0, 1, 2, 3, 4, 5, 6, 7];
            document.querySelectorAll('#rotation-pages-container input[type="checkbox"]').forEach(cb => {
                cb.checked = activePages.includes(parseInt(cb.value, 10));
            });
        }

        // Populate Quiet Hours & Pre-Meeting Alert controls (avoid overwriting while user is typing)
        const activeId = document.activeElement ? document.activeElement.id : '';
        if (data.quiet_hours) {
            const qh = data.quiet_hours;
            const qEn = document.getElementById('quiet-hours-enabled');
            const qStart = document.getElementById('quiet-start');
            const qEnd = document.getElementById('quiet-end');
            const qIdle = document.getElementById('quiet-wake-idle-mins');
            const qMsg = document.getElementById('quiet-message');
            if (qEn && activeId !== 'quiet-hours-enabled') qEn.checked = !!qh.enabled;
            if (qStart && qh.start && activeId !== 'quiet-start') qStart.value = qh.start;
            if (qEnd && qh.end && activeId !== 'quiet-end') qEnd.value = qh.end;
            if (qIdle && qh.wake_idle_mins && activeId !== 'quiet-wake-idle-mins') qIdle.value = String(qh.wake_idle_mins);
            if (qMsg && qh.message !== undefined && activeId !== 'quiet-message') qMsg.value = qh.message;
        }
        if (data.meeting_alert) {
            const ma = data.meeting_alert;
            const mEn = document.getElementById('meeting-alert-enabled');
            const mLead = document.getElementById('meeting-alert-lead-mins');
            if (mEn && activeId !== 'meeting-alert-enabled') mEn.checked = ma.enabled !== false;
            if (mLead && ma.lead_mins && activeId !== 'meeting-alert-lead-mins') mLead.value = String(ma.lead_mins);
        }
    } catch (err) {
        console.error("Failed to load profile configuration: ", err);
    }
}

// Google Analytics 4 Test Connection
async function testGa4Connection() {
    const propId = document.getElementById('ga-property-id').value.trim();
    const resultDiv = document.getElementById('ga4-test-result');
    if (!propId) {
        resultDiv.style.display = 'block';
        resultDiv.style.color = '#ef4444';
        resultDiv.textContent = '❌ Please enter a GA4 Property ID first.';
        return;
    }

    resultDiv.style.display = 'block';
    resultDiv.style.color = '#60a5fa';
    resultDiv.textContent = '🔄 Testing connection to GA4 Property...';

    try {
        const response = await fetch('/api/v1/ga4/test', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ property_id: propId, profile_id: profileId })
        });
        const res = await response.json();
        if (res.success) {
            resultDiv.style.color = '#10b981';
            resultDiv.textContent = `✅ ${res.message}`;
        } else {
            resultDiv.style.color = '#ef4444';
            resultDiv.textContent = `❌ ${res.error}`;
        }
    } catch (e) {
        resultDiv.style.color = '#ef4444';
        resultDiv.textContent = `❌ Test request failed: ${e}`;
    }
}

// Save GA4 Settings Independently
async function saveGa4Config() {
    const ga_property_id = document.getElementById('ga-property-id').value.trim();
    const payload = { ga_property_id };

    try {
        const response = await fetch(`/api/profiles/${profileId}/config`, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(payload)
        });
        
        if (response.ok) {
            showToast("GA4 Property settings saved successfully!");
        } else {
            showToast("Failed to save GA4 configuration.", false);
        }
    } catch (err) {
        console.error(err);
        showToast("Server error saving GA4 config.", false);
    }
}

// Save Polling Intervals
async function savePollingIntervals() {
    const tasks_calendar_mins = parseInt(document.getElementById('interval-tasks-calendar').value, 10);
    const weather_mins = parseInt(document.getElementById('interval-weather').value, 10);
    const stocks_mins = parseInt(document.getElementById('interval-stocks').value, 10);
    const antigravity_mins = parseInt(document.getElementById('interval-antigravity').value, 10);
    const ga4_mins = parseInt(document.getElementById('interval-ga4').value, 10);
    const gcp_mins = parseInt(document.getElementById('interval-gcp').value, 10);

    const payload = {
        profile_id: profileId,
        tasks_calendar_mins,
        weather_mins,
        stocks_mins,
        antigravity_mins,
        ga4_mins,
        gcp_mins
    };

    showToast("Saving intervals & triggering screen sync...");

    try {
        const response = await fetch('/api/v1/profile/intervals', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(payload)
        });
        const data = await response.json();
        if (response.ok) {
            showToast(data.message || "Sync intervals updated successfully!");
        } else {
            showToast(data.detail || "Failed to update intervals.", false);
        }
    } catch (err) {
        console.error(err);
        showToast("Network error updating intervals.", false);
    }
}

// Screen Auto-Rotate Configuration
async function saveScreenRotation() {
    const enabled = document.getElementById('rotation-enabled')?.checked ?? true;
    const interval_secs = parseInt(document.getElementById('rotation-interval-secs')?.value || '120', 10);
    const idle_pause_secs = parseInt(document.getElementById('rotation-idle-pause-secs')?.value || '300', 10);
    const skip_idle_spotify = document.getElementById('rotation-skip-spotify')?.checked ?? true;
    const pages = [];
    document.querySelectorAll('#rotation-pages-container input[type="checkbox"]').forEach(cb => {
        if (cb.checked) pages.push(parseInt(cb.value, 10));
    });

    try {
        const res = await fetch('/api/v1/profile/rotation', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
                profile_id: profileId,
                enabled,
                interval_secs,
                idle_pause_secs,
                pages,
                skip_idle_spotify
            })
        });
        const data = await res.json();
        if (res.ok) {
            showToast("🔄 Screen Auto-Rotate settings saved & synced!");
        } else {
            showToast(data.detail || "Failed to save rotation settings.", false);
        }
    } catch (err) {
        console.error(err);
        showToast("Network error saving rotation settings.", false);
    }
}

// Integration Health Status Bar
async function loadIntegrationHealth(showFeedback = false) {
    const container = document.getElementById('integration-health-pills');
    if (!container) return;

    const labels = {
        mqtt: 'MQTT',
        google: 'Google',
        spotify: 'Spotify',
        ga4: 'GA4',
        gcp: 'GCP Billing',
        antigravity: 'Antigravity',
    };

    const colorMap = {
        ok: { dot: '#10b981', bg: 'rgba(16, 185, 129, 0.12)', border: 'rgba(16, 185, 129, 0.35)', text: '#a7f3d0' },
        warning: { dot: '#f59e0b', bg: 'rgba(245, 158, 11, 0.12)', border: 'rgba(245, 158, 11, 0.35)', text: '#fde68a' },
        error: { dot: '#ef4444', bg: 'rgba(239, 68, 68, 0.16)', border: 'rgba(239, 68, 68, 0.45)', text: '#fecaca' },
        unconfigured: { dot: '#6b7280', bg: 'rgba(107, 114, 128, 0.12)', border: 'rgba(107, 114, 128, 0.3)', text: '#9ca3af' },
    };

    try {
        const res = await fetch(`/api/v1/health/integrations?profile_id=${encodeURIComponent(profileId)}`);
        if (!res.ok) return;
        const data = await res.json();
        const services = data.services || {};
        container.innerHTML = '';

        Object.keys(labels).forEach(key => {
            const info = services[key] || { status: 'unconfigured', message: 'Unknown' };
            const style = colorMap[info.status] || colorMap.unconfigured;
            const pill = document.createElement('span');
            const lastOkStr = info.last_ok_at ? `\nLast OK: ${info.last_ok_at}` : '';
            pill.title = `${labels[key]}: ${info.message || info.status}${lastOkStr}`;
            pill.style.cssText = `display:inline-flex;align-items:center;gap:6px;padding:4px 10px;border-radius:999px;font-size:0.78rem;font-weight:500;background:${style.bg};border:1px solid ${style.border};color:${style.text};cursor:help;`;
            const dot = document.createElement('span');
            dot.style.cssText = `width:7px;height:7px;border-radius:50%;background:${style.dot};display:inline-block;`;
            const text = document.createElement('span');
            const statusText = info.status === 'error' ? 'ERR' : (info.status === 'ok' ? 'OK' : (info.status === 'unconfigured' ? 'OFF' : 'WARN'));
            text.textContent = `${labels[key]}: ${statusText}`;
            pill.appendChild(dot);
            pill.appendChild(text);
            container.appendChild(pill);
        });

        if (showFeedback) {
            showToast(data.error_count > 0 ? `⚠️ ${data.error_count} integration(s) need attention!` : "✅ All integrations checked.");
        }
    } catch (err) {
        console.error("Failed to fetch integration health:", err);
    }
}

// Quiet Hours & Pre-Meeting Alert Configuration
async function saveDisplayFeatures() {
    const quiet_hours = {
        enabled: document.getElementById('quiet-hours-enabled')?.checked ?? false,
        start: document.getElementById('quiet-start')?.value || '22:00',
        end: document.getElementById('quiet-end')?.value || '07:00',
        wake_idle_mins: parseInt(document.getElementById('quiet-wake-idle-mins')?.value || '15', 10),
        message: (document.getElementById('quiet-message')?.value || 'Quiet Hours').trim(),
    };
    const meeting_alert = {
        enabled: document.getElementById('meeting-alert-enabled')?.checked ?? true,
        lead_mins: parseInt(document.getElementById('meeting-alert-lead-mins')?.value || '10', 10),
    };

    try {
        const res = await fetch('/api/v1/profile/display-features', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
                profile_id: profileId,
                quiet_hours,
                meeting_alert,
            })
        });
        const data = await res.json();
        if (res.ok) {
            showToast("🌙 Quiet Hours & Pre-Meeting Alert saved & synced to ESP32!");
        } else {
            showToast(data.detail || "Failed to save display features.", false);
        }
    } catch (err) {
        console.error(err);
        showToast("Network error saving display features.", false);
    }
}

// Google Calendars Multi-Selection Management
async function loadGoogleCalendars(selectedCalendars) {
    const container = document.getElementById('calendar-lists-container');
    if (!container) return;

    try {
        const response = await fetch(`/api/profiles/${profileId}/google-calendars`);
        if (!response.ok) {
            container.innerHTML = `<div style="font-size: 0.9rem; color: var(--danger);">Google Calendar API query failed. Try re-authorizing Google.</div>`;
            return;
        }
        const data = await response.json();

        if (!data || data.length === 0) {
            container.innerHTML = `<div style="font-size: 0.85rem; color: var(--text-muted);">No calendars found on this Google account.</div>`;
            return;
        }

        const activeSet = Array.isArray(selectedCalendars) ? selectedCalendars : ['primary'];
        container.innerHTML = '';
        data.forEach(cal => {
            const isChecked = activeSet.includes(cal.id) || (cal.primary && activeSet.includes('primary'));
            const item = document.createElement('label');
            item.className = 'checkbox-item';

            const cb = document.createElement('input');
            cb.type = 'checkbox';
            cb.value = cal.id;
            cb.checked = isChecked;
            cb.addEventListener('change', updateSelectedCalendars);

            const dot = document.createElement('span');
            dot.style.display = 'inline-block';
            dot.style.width = '10px';
            dot.style.height = '10px';
            dot.style.borderRadius = '50%';
            dot.style.backgroundColor = cal.backgroundColor || '#3b82f6';
            dot.style.flexShrink = '0';

            const labelText = document.createElement('span');
            const fullName = cal.primary ? `${cal.summary} (Primary)` : cal.summary;
            labelText.textContent = fullName;
            item.title = fullName;
            labelText.title = fullName;

            item.appendChild(cb);
            item.appendChild(dot);
            item.appendChild(labelText);
            container.appendChild(item);
        });
    } catch (err) {
        console.error(err);
        container.innerHTML = `<div style="font-size: 0.9rem; color: var(--danger);">Error fetching calendar list.</div>`;
    }
}

async function updateSelectedCalendars() {
    const checkboxes = document.querySelectorAll('#calendar-lists-container input[type="checkbox"]');
    const selected = [];
    checkboxes.forEach(cb => {
        if (cb.checked) selected.push(cb.value);
    });

    try {
        await fetch(`/api/profiles/${profileId}/config`, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ active_calendars: selected })
        });
        showToast("Calendars saved & synced to ESP32.");
    } catch (err) {
        console.error(err);
        showToast("Failed to save calendar selection.", false);
    }
}

// Google Task Lists Management
async function loadGoogleTaskLists(selectedLists) {
    const container = document.getElementById('task-lists-container');
    if (!container) return;

    try {
        const response = await fetch(`/api/profiles/${profileId}/google-lists`);
        if (!response.ok) {
            container.innerHTML = `<div style="font-size: 0.9rem; color: var(--danger);">Google API query failed. Try re-authorizing Google.</div>`;
            return;
        }
        const data = await response.json();
        
        if (data.length === 0) {
            container.innerHTML = `<div style="font-size: 0.85rem; color: var(--text-muted);">No task lists found on this Google account.</div>`;
            return;
        }

        container.innerHTML = '';
        data.forEach(lst => {
            const isChecked = selectedLists && selectedLists.includes(lst.id);
            const item = document.createElement('label');
            item.className = 'checkbox-item';
            item.title = lst.title;

            const cb = document.createElement('input');
            cb.type = 'checkbox';
            cb.value = lst.id;
            cb.checked = isChecked;
            cb.addEventListener('change', updateSelectedTaskLists);

            const span = document.createElement('span');
            span.textContent = lst.title;
            span.title = lst.title;

            item.appendChild(cb);
            item.appendChild(span);
            container.appendChild(item);
        });
    } catch (err) {
        console.error(err);
        container.innerHTML = `<div style="font-size: 0.9rem; color: var(--danger);">Error fetching list data.</div>`;
    }
}

async function updateSelectedTaskLists() {
    const checkboxes = document.querySelectorAll('#task-lists-container input[type="checkbox"]');
    const selected = [];
    checkboxes.forEach(cb => {
        if (cb.checked) selected.push(cb.value);
    });

    try {
        await fetch(`/api/profiles/${profileId}/config`, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ active_task_lists: selected })
        });
        showToast("Task lists selection saved.");
    } catch (err) {
        console.error(err);
    }
}

// Live Spotify Cover Art Preview (Original + 1-Bit Monochrome, auto-updates on track change)
let _lastSpotifyCoverKey = null;

async function refreshSpotifyCovers(forceReload = false) {
    const origEl = document.getElementById('spotify-cover-orig-preview');
    const monoEl = document.getElementById('spotify-cover-mono-preview');
    const titleEl = document.getElementById('spotify-preview-title');
    const artistEl = document.getElementById('spotify-preview-artist');
    if (!origEl && !monoEl) return;

    try {
        const res = await fetch(`/api/spotify/now-playing?profile_id=${encodeURIComponent(profileId)}`);
        if (!res.ok) return;
        const data = await res.json();

        if (titleEl && data.title) {
            titleEl.textContent = data.is_playing ? `▶ ${data.title}` : data.title;
        }
        if (artistEl && data.artist) {
            artistEl.textContent = data.artist;
        }

        const hash = data.cover_hash || '';
        const coverKey = `${hash}:${data.has_original ? 1 : 0}:${data.has_mono ? 1 : 0}`;
        if (forceReload || _lastSpotifyCoverKey === null || coverKey !== _lastSpotifyCoverKey) {
            _lastSpotifyCoverKey = coverKey;
            const qs = `profile_id=${encodeURIComponent(profileId)}&h=${encodeURIComponent(hash)}&t=${Date.now()}`;
            if (origEl && data.has_original) {
                origEl.src = `/api/spotify/cover_original.jpg?${qs}`;
            }
            if (monoEl && data.has_mono) {
                monoEl.src = `/api/spotify/cover.png?${qs}`;
            }
        }
    } catch (err) {
        console.error("Failed to refresh Spotify cover preview:", err);
    }
}

// Initial Dashboard Loading Routine
async function initializeDashboard() {
    await loadProfileConfig();
    await loadIntegrationHealth();
    await refreshSpotifyCovers(true);
    if (typeof loadGa4Properties === 'function') await loadGa4Properties();
    if (typeof loadGcpProjects === 'function') await loadGcpProjects();
    if (typeof loadPairedDevices === 'function') await loadPairedDevices();
    if (typeof fetchAPStatus === 'function') await fetchAPStatus();
    if (typeof loadStockWatchlist === 'function') await loadStockWatchlist();
}

// Launch on page ready
document.addEventListener('DOMContentLoaded', () => {
    initializeDashboard();
    
    // Polling states periodically (Rule 5)
    setInterval(loadProfileConfig, 15000);
    setInterval(loadIntegrationHealth, 15000);
    setInterval(() => refreshSpotifyCovers(false), 10000);
    if (typeof loadPairedDevices === 'function') setInterval(loadPairedDevices, 15000);
    if (typeof fetchAPStatus === 'function') setInterval(fetchAPStatus, 15000);
});

