import json
import os
import logging
from typing import Optional, Dict, Any
import httpx
from app.config import settings

logger = logging.getLogger("auth_service")

DEFAULT_POLLING_INTERVALS: Dict[str, int] = {
    "tasks_calendar_mins": 15,
    "stocks_mins": 5,
    "weather_mins": 30,
    "antigravity_mins": 1,
    "ga4_mins": 15,
    "gcp_mins": 30,
    "analytics_mins": 15,
    "time_sync_secs": 10
}

DEFAULT_SCREEN_ROTATION: Dict[str, Any] = {
    "enabled": True,
    "interval_secs": 120,
    "idle_pause_secs": 300,
    "pages": [0, 1, 2, 3, 4, 5, 6, 7],
    "skip_idle_spotify": True,
}

DEFAULT_QUIET_HOURS: Dict[str, Any] = {
    "enabled": False,
    "start": "22:00",
    "end": "07:00",
    "wake_idle_mins": 15,
    "message": "Quiet Hours",
}

DEFAULT_MEETING_ALERT: Dict[str, Any] = {
    "enabled": True,
    "lead_mins": 10,
}

def load_profile_settings(profile_id: str) -> Dict[str, Any]:
    """Loads settings.json for a specific profile, ensuring defaults exist."""
    profile_dir = os.path.join(settings.TOKENS_DIR, "profiles", profile_id)
    settings_path = os.path.join(profile_dir, "settings.json")
    if not os.path.exists(settings_path):
        return {"polling_intervals": DEFAULT_POLLING_INTERVALS.copy()}
    try:
        with open(settings_path, "r", encoding="utf-8") as f:
            data = json.load(f)
            if not isinstance(data, dict):
                data = {}
            if "polling_intervals" not in data or not isinstance(data["polling_intervals"], dict):
                data["polling_intervals"] = DEFAULT_POLLING_INTERVALS.copy()
            else:
                # Merge missing keys
                for k, v in DEFAULT_POLLING_INTERVALS.items():
                    if k not in data["polling_intervals"]:
                        data["polling_intervals"][k] = v
            return data
    except Exception as e:
        logger.error(f"Failed to load settings for profile {profile_id}: {e}")
        return {"polling_intervals": DEFAULT_POLLING_INTERVALS.copy()}

def get_profile_polling_intervals(profile_id: str) -> Dict[str, int]:
    """Returns polling intervals for a specific profile with fallback to defaults."""
    settings_data = load_profile_settings(profile_id)
    intervals = settings_data.get("polling_intervals", {})
    merged = DEFAULT_POLLING_INTERVALS.copy()
    if isinstance(intervals, dict):
        for k, v in intervals.items():
            if k in merged and isinstance(v, (int, float)) and v > 0:
                merged[k] = int(v)
    return merged


def normalize_screen_rotation(raw: Optional[Dict[str, Any]]) -> Dict[str, Any]:
    """Normalizes and clamps screen auto-rotation config against safe bounds."""
    cfg = {
        "enabled": DEFAULT_SCREEN_ROTATION["enabled"],
        "interval_secs": DEFAULT_SCREEN_ROTATION["interval_secs"],
        "idle_pause_secs": DEFAULT_SCREEN_ROTATION["idle_pause_secs"],
        "pages": list(DEFAULT_SCREEN_ROTATION["pages"]),
        "skip_idle_spotify": DEFAULT_SCREEN_ROTATION["skip_idle_spotify"],
    }
    if not isinstance(raw, dict):
        return cfg

    if "enabled" in raw and raw["enabled"] is not None:
        cfg["enabled"] = bool(raw["enabled"])
    if "interval_secs" in raw and raw["interval_secs"] is not None:
        try:
            cfg["interval_secs"] = max(15, min(3600, int(raw["interval_secs"])))
        except (ValueError, TypeError):
            pass
    if "idle_pause_secs" in raw and raw["idle_pause_secs"] is not None:
        try:
            cfg["idle_pause_secs"] = max(0, min(3600, int(raw["idle_pause_secs"])))
        except (ValueError, TypeError):
            pass
    if "pages" in raw and isinstance(raw["pages"], list):
        valid_pages = []
        for p in raw["pages"]:
            try:
                pi = int(p)
                if 0 <= pi <= 7 and pi not in valid_pages:
                    valid_pages.append(pi)
            except (ValueError, TypeError):
                continue
        cfg["pages"] = sorted(valid_pages)
    if "skip_idle_spotify" in raw and raw["skip_idle_spotify"] is not None:
        cfg["skip_idle_spotify"] = bool(raw["skip_idle_spotify"])
    return cfg


def get_profile_screen_rotation(profile_id: str) -> Dict[str, Any]:
    """Returns normalized screen auto-rotation configuration for a profile."""
    settings_data = load_profile_settings(profile_id)
    return normalize_screen_rotation(settings_data.get("screen_rotation"))


def _normalize_hhmm(val: Any, fallback: str) -> str:
    """Validates an HH:MM 24-hour clock string, returning fallback on invalid input."""
    if not isinstance(val, str):
        return fallback
    parts = val.strip().split(":")
    if len(parts) != 2:
        return fallback
    try:
        hh = int(parts[0])
        mm = int(parts[1])
        if 0 <= hh <= 23 and 0 <= mm <= 59:
            return f"{hh:02d}:{mm:02d}"
    except ValueError:
        pass
    return fallback


def normalize_quiet_hours(raw: Optional[Dict[str, Any]]) -> Dict[str, Any]:
    """Normalizes Quiet Hours + ESP32 Deep Sleep configuration."""
    cfg = dict(DEFAULT_QUIET_HOURS)
    if not isinstance(raw, dict):
        return cfg
    if "enabled" in raw and raw["enabled"] is not None:
        cfg["enabled"] = bool(raw["enabled"])
    if "start" in raw and raw["start"] is not None:
        cfg["start"] = _normalize_hhmm(raw["start"], cfg["start"])
    if "end" in raw and raw["end"] is not None:
        cfg["end"] = _normalize_hhmm(raw["end"], cfg["end"])
    if "wake_idle_mins" in raw and raw["wake_idle_mins"] is not None:
        try:
            cfg["wake_idle_mins"] = max(1, min(180, int(raw["wake_idle_mins"])))
        except (ValueError, TypeError):
            pass
    if "message" in raw and isinstance(raw["message"], str):
        cleaned = raw["message"].strip()[:48]
        cfg["message"] = cleaned or DEFAULT_QUIET_HOURS["message"]
    return cfg


def normalize_meeting_alert(raw: Optional[Dict[str, Any]]) -> Dict[str, Any]:
    """Normalizes Pre-Meeting Calendar Alert configuration."""
    cfg = dict(DEFAULT_MEETING_ALERT)
    if not isinstance(raw, dict):
        return cfg
    if "enabled" in raw and raw["enabled"] is not None:
        cfg["enabled"] = bool(raw["enabled"])
    if "lead_mins" in raw and raw["lead_mins"] is not None:
        try:
            cfg["lead_mins"] = max(1, min(60, int(raw["lead_mins"])))
        except (ValueError, TypeError):
            pass
    return cfg


def get_profile_quiet_hours(profile_id: str) -> Dict[str, Any]:
    """Returns normalized Quiet Hours configuration for a profile."""
    settings_data = load_profile_settings(profile_id)
    return normalize_quiet_hours(settings_data.get("quiet_hours"))


def get_profile_meeting_alert(profile_id: str) -> Dict[str, Any]:
    """Returns normalized Pre-Meeting Alert configuration for a profile."""
    settings_data = load_profile_settings(profile_id)
    return normalize_meeting_alert(settings_data.get("meeting_alert"))


def get_profile_display_config(profile_id: str) -> Dict[str, Any]:
    """Returns the complete ESP32 display_config payload (rotation + quiet_hours + meeting_alert)."""
    cfg = get_profile_screen_rotation(profile_id)
    cfg["quiet_hours"] = get_profile_quiet_hours(profile_id)
    cfg["meeting_alert"] = get_profile_meeting_alert(profile_id)
    return cfg

def save_profile_settings(profile_id: str, data: Dict[str, Any]):
    """Saves settings.json for a specific profile."""
    profile_dir = os.path.join(settings.TOKENS_DIR, "profiles", profile_id)
    os.makedirs(profile_dir, exist_ok=True)
    settings_path = os.path.join(profile_dir, "settings.json")
    try:
        with open(settings_path, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=2, ensure_ascii=False)
    except Exception as e:
        logger.error(f"Failed to save settings for profile {profile_id}: {e}")

class ProfileTokenManager:
    """Manages secure reading, writing, and auto-refreshing of OAuth2 tokens per profile."""
    
    def __init__(self, profile_id: str, service_name: str):
        self.profile_id = profile_id
        self.service_name = service_name
        self.profile_dir = os.path.join(settings.TOKENS_DIR, "profiles", profile_id)
        self.token_path = os.path.join(self.profile_dir, f"{service_name.lower()}_tokens.json")
        os.makedirs(self.profile_dir, exist_ok=True)

    def save_tokens(self, token_data: Dict[str, Any]):
        """Persists token dictionary to disk."""
        try:
            with open(self.token_path, "w", encoding="utf-8") as f:
                json.dump(token_data, f, indent=2, ensure_ascii=False)
            logger.info(f"Successfully saved {self.service_name} credentials for profile {self.profile_id} to disk.")
        except Exception as e:
            logger.error(f"Failed to save {self.service_name} credentials for profile {self.profile_id}: {e}")

    def load_tokens(self) -> Optional[Dict[str, Any]]:
        """Loads cached tokens from disk, checking profile directory first then root tokens fallback."""
        target_path = self.token_path
        if not os.path.exists(target_path):
            # Fallback check for single-user / legacy tokens at root TOKENS_DIR
            root_fallback = os.path.join(settings.TOKENS_DIR, f"{self.service_name.lower()}_tokens.json")
            if os.path.exists(root_fallback):
                target_path = root_fallback
                logger.info(f"Using root token fallback for {self.service_name} on profile {self.profile_id}")
            else:
                return None
        try:
            with open(target_path, "r", encoding="utf-8") as f:
                data = json.load(f)
            # If loaded from root fallback, auto-migrate to profile directory for future calls
            if target_path != self.token_path:
                self.save_tokens(data)
            return data
        except Exception as e:
            logger.error(f"Failed to load {self.service_name} credentials for profile {self.profile_id}: {e}")
            return None

    def has_credentials(self) -> bool:
        """Checks if a valid refresh token exists on disk."""
        tokens = self.load_tokens()
        return tokens is not None and "refresh_token" in tokens


def get_google_auth_url(profile_id: str) -> str:
    """Generates the Google OAuth2 authorization URL."""
    # If this is the main login session, use global client_id and request identity + integration scopes
    if profile_id == "login_session":
        client_id = settings.GOOGLE_CLIENT_ID
        redirect_uri = settings.GOOGLE_REDIRECT_URI
        scopes = [
            "openid",
            "https://www.googleapis.com/auth/userinfo.email",
            "https://www.googleapis.com/auth/userinfo.profile",
            "https://www.googleapis.com/auth/calendar.readonly",
            "https://www.googleapis.com/auth/tasks.readonly",
            "https://www.googleapis.com/auth/analytics.readonly"
        ]
    else:
        # Load from profile settings if available, fallback to global
        prof_settings = load_profile_settings(profile_id)
        client_id = prof_settings.get("google_client_id") or settings.GOOGLE_CLIENT_ID
        redirect_uri = prof_settings.get("google_redirect_uri") or settings.GOOGLE_REDIRECT_URI
        scopes = [
            "https://www.googleapis.com/auth/calendar.readonly",
            "https://www.googleapis.com/auth/tasks.readonly",
            "https://www.googleapis.com/auth/analytics.readonly"
        ]
        
    params = {
        "client_id": client_id,
        "redirect_uri": redirect_uri,
        "response_type": "code",
        "scope": " ".join(scopes),
        "access_type": "offline",
        "prompt": "consent",
        "state": profile_id
    }
    query_string = "&".join(f"{k}={v}" for k, v in params.items())
    return f"https://accounts.google.com/o/oauth2/v2/auth?{query_string}"


async def exchange_google_code_for_login(code: str) -> Optional[Dict[str, Any]]:
    """Exchanges code, gets user profile info, creates profile folder, and returns tokens + profile_id."""
    client_id = settings.GOOGLE_CLIENT_ID
    client_secret = settings.GOOGLE_CLIENT_SECRET
    redirect_uri = settings.GOOGLE_REDIRECT_URI
    
    url = "https://oauth2.googleapis.com/token"
    data = {
        "code": code,
        "client_id": client_id,
        "client_secret": client_secret,
        "redirect_uri": redirect_uri,
        "grant_type": "authorization_code"
    }
    
    async with httpx.AsyncClient() as client:
        try:
            response = await client.post(url, data=data)
            if response.status_code != 200:
                logger.error(f"Google code exchange for login failed: {response.status_code} - {response.text}")
                return None
                
            token_data = response.json()
            access_token = token_data.get("access_token")
            if not access_token:
                logger.error("No access token found in Google OAuth response.")
                return None
                
            # Call Google Userinfo API to get email
            info_response = await client.get(
                "https://www.googleapis.com/oauth2/v3/userinfo",
                headers={"Authorization": f"Bearer {access_token}"}
            )
            if info_response.status_code != 200:
                logger.error(f"Google Userinfo API failed: {info_response.status_code} - {info_response.text}")
                return None
                
            user_info = info_response.json()
            email = user_info.get("email")
            if not email:
                logger.error("No email address found in Google Userinfo response.")
                return None
                
            # Sanitize email to form profile_id
            profile_id = email.replace("@", "_").replace(".", "_")
            
            # Create profile folder and settings if not exists
            profile_dir = os.path.join(settings.TOKENS_DIR, "profiles", profile_id)
            if not os.path.exists(profile_dir):
                os.makedirs(profile_dir, exist_ok=True)
                
            settings_path = os.path.join(profile_dir, "settings.json")
            if not os.path.exists(settings_path):
                # Save initial settings
                prof_name = user_info.get("name") or email.split("@")[0].title()
                with open(settings_path, "w", encoding="utf-8") as f:
                    json.dump({"profile_name": prof_name}, f, indent=2, ensure_ascii=False)
            
            # Save Google tokens inside profile folder (preserve existing refresh_token if omitted on re-login)
            mgr = ProfileTokenManager(profile_id, "Google")
            if "refresh_token" not in token_data:
                existing = mgr.load_tokens()
                if existing and "refresh_token" in existing:
                    token_data["refresh_token"] = existing["refresh_token"]
            mgr.save_tokens(token_data)
            
            return {
                "profile_id": profile_id,
                "email": email,
                "name": user_info.get("name"),
                "tokens": token_data
            }
        except Exception as e:
            logger.error(f"Error during Google code exchange for login: {e}")
            return None


async def exchange_google_code(profile_id: str, code: str) -> Optional[Dict[str, Any]]:
    """Exchanges Google auth code for access & refresh tokens."""
    prof_settings = load_profile_settings(profile_id)
    client_id = prof_settings.get("google_client_id") or settings.GOOGLE_CLIENT_ID
    client_secret = prof_settings.get("google_client_secret") or settings.GOOGLE_CLIENT_SECRET
    redirect_uri = prof_settings.get("google_redirect_uri") or settings.GOOGLE_REDIRECT_URI
    
    url = "https://oauth2.googleapis.com/token"
    data = {
        "code": code,
        "client_id": client_id,
        "client_secret": client_secret,
        "redirect_uri": redirect_uri,
        "grant_type": "authorization_code"
    }
    async with httpx.AsyncClient() as client:
        try:
            response = await client.post(url, data=data)
            if response.status_code == 200:
                token_data = response.json()
                mgr = ProfileTokenManager(profile_id, "Google")
                if "refresh_token" not in token_data:
                    existing = mgr.load_tokens()
                    if existing and "refresh_token" in existing:
                        token_data["refresh_token"] = existing["refresh_token"]
                mgr.save_tokens(token_data)
                return token_data
            else:
                logger.error(f"Google code exchange failed for profile {profile_id}: {response.status_code} - {response.text}")
                return None
        except Exception as e:
            logger.error(f"Error during Google code exchange for profile {profile_id}: {e}")
            return None


async def refresh_google_token(profile_id: str) -> Optional[str]:
    """Refreshes the Google access token silently using cached refresh token."""
    mgr = ProfileTokenManager(profile_id, "Google")
    cached = mgr.load_tokens()
    if not cached or "refresh_token" not in cached:
        logger.warning(f"No Google refresh token available for profile {profile_id} to refresh access token.")
        return None
        
    prof_settings = load_profile_settings(profile_id)
    client_id = prof_settings.get("google_client_id") or settings.GOOGLE_CLIENT_ID
    client_secret = prof_settings.get("google_client_secret") or settings.GOOGLE_CLIENT_SECRET
    
    url = "https://oauth2.googleapis.com/token"
    data = {
        "client_id": client_id,
        "client_secret": client_secret,
        "refresh_token": cached["refresh_token"],
        "grant_type": "refresh_token"
    }
    async with httpx.AsyncClient() as client:
        try:
            response = await client.post(url, data=data)
            if response.status_code == 200:
                new_data = response.json()
                if "refresh_token" not in new_data:
                    new_data["refresh_token"] = cached["refresh_token"]
                mgr.save_tokens(new_data)
                return new_data["access_token"]
            else:
                if response.status_code == 400 and "invalid_grant" in response.text:
                    logger.error(
                        f"Google refresh token expired/revoked (invalid_grant) for profile {profile_id}. "
                        "If your Google Cloud OAuth Consent Screen is in 'Testing' mode, refresh tokens expire every 7 days — "
                        "publish the app to 'Production' or re-authenticate in the AuraDeck dashboard."
                    )
                else:
                    logger.error(f"Google token refresh failed for profile {profile_id}: {response.status_code} - {response.text}")
                return None
        except Exception as e:
            logger.error(f"Error during Google token refresh for profile {profile_id}: {e}")
            return None


# --- Spotify Auth Services ---

def get_spotify_auth_url(profile_id: str) -> str:
    """Generates the Spotify OAuth2 authorization URL."""
    prof_settings = load_profile_settings(profile_id)
    client_id = prof_settings.get("spotify_client_id") or settings.SPOTIFY_CLIENT_ID
    redirect_uri = prof_settings.get("spotify_redirect_uri") or settings.SPOTIFY_REDIRECT_URI
    
    scopes = ["user-read-currently-playing", "user-read-playback-state", "user-modify-playback-state"]
    params = {
        "client_id": client_id,
        "redirect_uri": redirect_uri,
        "response_type": "code",
        "scope": " ".join(scopes),
        "show_dialog": "true",
        "state": profile_id
    }
    query_string = "&".join(f"{k}={v}" for k, v in params.items())
    return f"https://accounts.spotify.com/authorize?{query_string}"


async def exchange_spotify_code(profile_id: str, code: str) -> Optional[Dict[str, Any]]:
    """Exchanges Spotify auth code for access & refresh tokens."""
    prof_settings = load_profile_settings(profile_id)
    client_id = prof_settings.get("spotify_client_id") or settings.SPOTIFY_CLIENT_ID
    client_secret = prof_settings.get("spotify_client_secret") or settings.SPOTIFY_CLIENT_SECRET
    redirect_uri = prof_settings.get("spotify_redirect_uri") or settings.SPOTIFY_REDIRECT_URI
    
    url = "https://accounts.spotify.com/api/token"
    data = {
        "code": code,
        "redirect_uri": redirect_uri,
        "grant_type": "authorization_code"
    }
    auth = (client_id, client_secret)
    async with httpx.AsyncClient() as client:
        try:
            response = await client.post(url, data=data, auth=auth)
            if response.status_code == 200:
                token_data = response.json()
                mgr = ProfileTokenManager(profile_id, "Spotify")
                mgr.save_tokens(token_data)
                return token_data
            else:
                logger.error(f"Spotify code exchange failed for profile {profile_id}: {response.status_code} - {response.text}")
                return None
        except Exception as e:
            logger.error(f"Error during Spotify code exchange for profile {profile_id}: {e}")
            return None


async def refresh_spotify_token(profile_id: str) -> Optional[str]:
    """Refreshes the Spotify access token silently."""
    mgr = ProfileTokenManager(profile_id, "Spotify")
    cached = mgr.load_tokens()
    if not cached or "refresh_token" not in cached:
        logger.warning(f"No Spotify refresh token available for profile {profile_id} to refresh access token.")
        return None
        
    prof_settings = load_profile_settings(profile_id)
    client_id = prof_settings.get("spotify_client_id") or settings.SPOTIFY_CLIENT_ID
    client_secret = prof_settings.get("spotify_client_secret") or settings.SPOTIFY_CLIENT_SECRET
    
    url = "https://accounts.spotify.com/api/token"
    data = {
        "grant_type": "refresh_token",
        "refresh_token": cached["refresh_token"]
    }
    auth = (client_id, client_secret)
    async with httpx.AsyncClient() as client:
        try:
            response = await client.post(url, data=data, auth=auth)
            if response.status_code == 200:
                new_data = response.json()
                if "refresh_token" not in new_data:
                    new_data["refresh_token"] = cached["refresh_token"]
                mgr.save_tokens(new_data)
                return new_data["access_token"]
            else:
                logger.error(f"Spotify token refresh failed for profile {profile_id}: {response.status_code} - {response.text}")
                return None
        except Exception as e:
            logger.error(f"Error during Spotify token refresh for profile {profile_id}: {e}")
            return None
