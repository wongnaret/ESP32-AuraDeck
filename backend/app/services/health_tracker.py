"""
Modular Integration Health Tracker for AuraDeck Backend.

Tracks live sync status ("ok", "warning", "error", "unconfigured") per profile across
all external integrations (Google OAuth, Spotify, GA4, GCP Billing, Antigravity) plus
the local MQTT broker, and builds compact payloads for both the Web UI and ESP32 Header.
"""

from datetime import datetime
import threading
from typing import Any, Dict, List, Optional

_LOCK = threading.Lock()

# _STATE[profile_id][service_name] = {status, message, last_ok_at, last_check_at}
_STATE: Dict[str, Dict[str, Dict[str, Any]]] = {}

# Track last published ESP32 health fingerprint per profile to avoid redundant MQTT publishes
_LAST_PUBLISHED_ESP_PAYLOAD: Dict[str, Dict[str, Any]] = {}

TRACKED_SERVICES = ("mqtt", "google", "spotify", "ga4", "gcp", "antigravity")


def _now_iso() -> str:
    return datetime.now().astimezone().isoformat(timespec="seconds")


def record_service_health(
    profile_id: str,
    service: str,
    status: str,
    message: str = "",
) -> Dict[str, Any]:
    """Records the latest health check outcome for a service under a profile."""
    norm_status = status if status in ("ok", "warning", "error", "unconfigured") else "warning"
    ts = _now_iso()
    with _LOCK:
        prof_map = _STATE.setdefault(profile_id, {})
        prev = prof_map.get(service, {})
        last_ok = ts if norm_status == "ok" else prev.get("last_ok_at")
        entry = {
            "status": norm_status,
            "message": message or norm_status.upper(),
            "last_ok_at": last_ok,
            "last_check_at": ts,
        }
        prof_map[service] = entry
        return dict(entry)


def get_profile_health_summary(
    profile_id: str,
    mqtt_connected: bool,
    google_configured: Optional[bool] = None,
    spotify_configured: Optional[bool] = None,
) -> Dict[str, Any]:
    """Returns full integration health dictionary for Web Dashboard rendering."""
    ts = _now_iso()
    with _LOCK:
        prof_map = dict(_STATE.get(profile_id, {}))

    services: Dict[str, Dict[str, Any]] = {}

    # 1. MQTT Broker (live)
    services["mqtt"] = {
        "status": "ok" if mqtt_connected else "error",
        "message": "Broker connected" if mqtt_connected else "Broker disconnected",
        "last_ok_at": ts if mqtt_connected else None,
        "last_check_at": ts,
    }

    # 2. Per-profile integrations
    defaults = {
        "google": (
            "unconfigured" if google_configured is False else "warning",
            "Not connected" if google_configured is False else "Waiting for first sync",
        ),
        "spotify": (
            "unconfigured" if spotify_configured is False else "warning",
            "Not connected" if spotify_configured is False else "Waiting for first sync",
        ),
        "ga4": ("warning", "Waiting for first sync"),
        "gcp": ("warning", "Waiting for first sync"),
        "antigravity": ("warning", "Waiting for first sync"),
    }

    for svc, (def_status, def_msg) in defaults.items():
        if svc in prof_map:
            entry = dict(prof_map[svc])
            # If user explicitly disconnected credentials, reflect unconfigured
            if svc == "google" and google_configured is False:
                entry["status"] = "unconfigured"
                entry["message"] = "Not connected"
            elif svc == "spotify" and spotify_configured is False:
                entry["status"] = "unconfigured"
                entry["message"] = "Not connected"
            services[svc] = entry
        else:
            services[svc] = {
                "status": def_status,
                "message": def_msg,
                "last_ok_at": None,
                "last_check_at": None,
            }

    failed_services: List[str] = [k for k, v in services.items() if v["status"] == "error"]
    warning_services: List[str] = [k for k, v in services.items() if v["status"] == "warning"]

    if failed_services:
        overall = "error"
    elif warning_services:
        overall = "warning"
    else:
        overall = "ok"

    return {
        "profile_id": profile_id,
        "overall": overall,
        "error_count": len(failed_services),
        "warning_count": len(warning_services),
        "failed": failed_services,
        "services": services,
        "checked_at": ts,
    }


def build_esp32_health_payload(
    profile_id: str,
    mqtt_connected: bool,
    google_configured: Optional[bool] = None,
    spotify_configured: Optional[bool] = None,
) -> Dict[str, Any]:
    """Builds a minimal MQTT payload for the ESP32 persistent header alert indicator."""
    summary = get_profile_health_summary(
        profile_id=profile_id,
        mqtt_connected=mqtt_connected,
        google_configured=google_configured,
        spotify_configured=spotify_configured,
    )
    return {
        "overall": summary["overall"],
        "error_count": summary["error_count"],
        "warning_count": summary["warning_count"],
        "failed": summary["failed"],
    }


def should_publish_esp32_health(profile_id: str, payload: Dict[str, Any], force: bool = False) -> bool:
    """Returns True when the ESP32 health payload changed since last publish (or forced)."""
    with _LOCK:
        prev = _LAST_PUBLISHED_ESP_PAYLOAD.get(profile_id)
        if force or prev != payload:
            _LAST_PUBLISHED_ESP_PAYLOAD[profile_id] = dict(payload)
            return True
        return False


def reset_health_state():
    """Clears in-memory health state (used by unit tests)."""
    with _LOCK:
        _STATE.clear()
        _LAST_PUBLISHED_ESP_PAYLOAD.clear()
