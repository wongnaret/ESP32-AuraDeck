import logging
import time
import httpx
from typing import Dict, Any

from app.services.google_auth import ProfileTokenManager, refresh_spotify_token
from app.config import settings

logger = logging.getLogger("spotify_service")

# Account-wide Spotify 429 rate-limit backoff deadline (Unix epoch seconds)
_RATE_LIMIT_UNTIL: float = 0.0

# In-memory cache of last known Spotify playback state per profile (for Web UI preview without extra API calls)
_LAST_SPOTIFY_STATE: Dict[str, Dict[str, Any]] = {}


def get_cached_spotify_state(profile_id: str) -> Dict[str, Any]:
    """Returns the last polled Spotify playback metadata for a profile (no network calls)."""
    return dict(_LAST_SPOTIFY_STATE.get(profile_id, {}))


def get_spotify_rate_limit_remaining() -> int:
    """Returns remaining seconds in the current Spotify 429 Retry-After backoff window."""
    rem = int(_RATE_LIMIT_UNTIL - time.time())
    return rem if rem > 0 else 0


def reset_spotify_rate_limit() -> None:
    """Clears Spotify rate-limit backoff state (for tests or manual reset)."""
    global _RATE_LIMIT_UNTIL
    _RATE_LIMIT_UNTIL = 0.0

import io
import os
import hashlib
from PIL import Image

async def process_monochrome_album_art(image_url: str, profile_id: str) -> str:
    """
    Downloads Spotify cover image, resizes to 80x80 pixels, and converts to 1-bit Floyd-Steinberg dithered image.
    Saves PNG (for Web Dashboard preview) and BMP (for ESP32 hardware display).
    Returns unique image hash string.
    """
    if not image_url:
        return ""
        
    url_hash = hashlib.md5(image_url.encode('utf-8')).hexdigest()[:10]
    out_dir = os.path.join(settings.TOKENS_DIR, "profiles", profile_id)
    os.makedirs(out_dir, exist_ok=True)
    
    png_path = os.path.join(out_dir, "spotify_cover.png")
    bmp_path = os.path.join(out_dir, "spotify_cover.bmp")
    orig_path = os.path.join(out_dir, "spotify_cover_orig.jpg")
    hash_path = os.path.join(out_dir, "spotify_cover.hash")
    
    if os.path.exists(hash_path):
        try:
            with open(hash_path, "r", encoding="utf-8") as f:
                if (
                    f.read().strip() == url_hash
                    and os.path.exists(png_path)
                    and os.path.exists(bmp_path)
                    and os.path.exists(orig_path)
                ):
                    return url_hash
        except Exception:
            pass

    try:
        async with httpx.AsyncClient() as client:
            res = await client.get(image_url, timeout=5.0)
            if res.status_code == 200:
                orig_img = Image.open(io.BytesIO(res.content)).convert("RGB")

                # Save crisp original full-color preview (240x240 JPEG) for Web Dashboard side-by-side comparison
                preview_color = orig_img.resize((240, 240), Image.Resampling.LANCZOS)
                preview_color.save(orig_path, format="JPEG", quality=88)

                # Resize to 80x80 and convert to 1-bit Floyd-Steinberg dithered monochrome
                img = orig_img.resize((80, 80), Image.Resampling.LANCZOS)
                mono_img = img.convert("1", dither=Image.Dither.FLOYDSTEINBERG)
                mono_img.save(png_path, format="PNG")
                mono_img.save(bmp_path, format="BMP")
                
                with open(hash_path, "w", encoding="utf-8") as f:
                    f.write(url_hash)
                    
                logger.info(f"Generated original + 1-bit monochrome Spotify cover art for profile {profile_id} (hash: {url_hash})")
                return url_hash
    except Exception as e:
        logger.error(f"Failed to generate monochrome cover art: {e}")
        
    return ""

async def get_spotify_currently_playing(profile_id: str = "default") -> Dict[str, Any]:
    """
    Fetches the currently playing track or podcast episode from Spotify for a specific profile.
    Handles token refreshing on 401, respects 429 Retry-After backoff globally across profiles,
    and returns structured error metadata so callers can preserve retained MQTT state & update health.
    """
    global _RATE_LIMIT_UNTIL

    fallback_state = {
        "is_playing": False,
        "title": "Not Playing",
        "artist": "N/A",
        "album": "",
        "progress_ms": 0,
        "duration_ms": 0,
        "album_art_url": "",
        "cover_hash": "",
        "has_lyrics": False,
        "current_lyric": "",
        "next_lyric": ""
    }

    rem = get_spotify_rate_limit_remaining()
    if rem > 0:
        return {
            **fallback_state,
            "error": f"Rate limited (429) — retrying in {rem}s",
            "rate_limited": True,
            "retry_after_secs": rem,
        }

    mgr = ProfileTokenManager(profile_id, "Spotify")
    tokens = mgr.load_tokens()
    if not tokens or "access_token" not in tokens:
        logger.debug(f"Spotify credentials are not configured or missing for profile {profile_id}.")
        return fallback_state

    access_token = tokens["access_token"]
    url = "https://api.spotify.com/v1/me/player/currently-playing?additional_types=track,episode"

    async def fetch(token: str) -> httpx.Response:
        async with httpx.AsyncClient() as client:
            return await client.get(url, headers={"Authorization": f"Bearer {token}"}, timeout=5.0)

    try:
        response = await fetch(access_token)

        # Handle expired token gracefully
        if response.status_code == 401:
            logger.info(f"Spotify access token expired for profile {profile_id}. Attempting token refresh...")
            new_access_token = await refresh_spotify_token(profile_id)
            if new_access_token:
                response = await fetch(new_access_token)
            else:
                logger.error(f"Failed to refresh Spotify token for profile {profile_id}.")
                return {**fallback_state, "error": "Spotify token expired — reconnect required"}

        if response.status_code == 429:
            raw_retry = response.headers.get("Retry-After", "60")
            try:
                retry_secs = int(float(raw_retry))
            except (ValueError, TypeError):
                retry_secs = 60
            # Add a small safety buffer and minimum 60s so Spotify's rolling window clears cleanly
            backoff_secs = max(60, retry_secs + 5)
            _RATE_LIMIT_UNTIL = time.time() + backoff_secs
            logger.warning(
                f"⏳ Spotify 429 Too Many Requests for profile '{profile_id}' "
                f"(Retry-After={raw_retry}s). Backing off for {backoff_secs}s."
            )
            return {
                **fallback_state,
                "error": f"Rate limited (429) — retrying in {backoff_secs}s",
                "rate_limited": True,
                "retry_after_secs": backoff_secs,
            }

        if response.status_code == 403:
            logger.error(f"Spotify API returned 403 Forbidden for profile '{profile_id}' (check Premium & Developer User Management).")
            return {**fallback_state, "error": "Spotify 403 Forbidden (check Premium / User Management)"}

        if response.status_code == 204:
            # 204 means active session but nothing currently playing
            _RATE_LIMIT_UNTIL = 0.0
            return fallback_state

        if response.status_code == 200:
            _RATE_LIMIT_UNTIL = 0.0
            data = response.json()
            if not data or "item" not in data or data["item"] is None:
                return fallback_state

            item = data.get("item", {})
            track_id = item.get("id", "")
            track_title = item.get("name", "Unknown Title")
            artists = item.get("artists", [])
            if artists:
                artist_names = ", ".join([artist.get("name", "") for artist in artists])
            elif isinstance(item.get("show"), dict):
                # Podcast episode fallback
                artist_names = item["show"].get("name", "Podcast")
            else:
                artist_names = "Unknown"
            
            # Extract album (or podcast show) metadata
            album = item.get("album") or item.get("show") or {}
            album_name = album.get("name", "")
            
            # Extract smallest / medium album cover image URL
            album_art_url = ""
            images = item.get("images") or album.get("images") or []
            if images:
                album_art_url = images[0].get("url", "")

            cover_hash = ""
            if album_art_url:
                cover_hash = await process_monochrome_album_art(album_art_url, profile_id)

            progress_ms = data.get("progress_ms", 0)
            duration_ms = item.get("duration_ms", 0)

            # Fetch active synced lyrics lines from LRCLIB (skip for podcast episodes)
            lyrics_info = {"has_lyrics": False, "current_lyric": "", "next_lyric": ""}
            if data.get("currently_playing_type") != "episode":
                from app.services.lyrics import get_active_lyrics_lines
                lyrics_info = await get_active_lyrics_lines(
                    track_id=track_id,
                    track_name=track_title,
                    artist_name=artist_names,
                    album_name=album_name,
                    duration_ms=duration_ms,
                    progress_ms=progress_ms
                )

            result_payload = {
                "is_playing": data.get("is_playing", False),
                "title": track_title,
                "artist": artist_names,
                "album": album_name,
                "progress_ms": progress_ms,
                "duration_ms": duration_ms,
                "album_art_url": album_art_url,
                "cover_hash": cover_hash,
                "has_lyrics": lyrics_info.get("has_lyrics", False),
                "current_lyric": lyrics_info.get("current_lyric", ""),
                "next_lyric": lyrics_info.get("next_lyric", "")
            }
            _LAST_SPOTIFY_STATE[profile_id] = dict(result_payload)
            return result_payload

        logger.warning(f"Spotify API returned unexpected status code: {response.status_code} for profile {profile_id}")
        return {**fallback_state, "error": f"Spotify HTTP {response.status_code}"}

    except httpx.RequestError as e:
        logger.error(f"Network error while calling Spotify API for profile {profile_id}: {e}")
        return {**fallback_state, "error": "Spotify network error"}
    except Exception as e:
        logger.error(f"Unexpected error in Spotify currently playing parser for profile {profile_id}: {e}")
        return {**fallback_state, "error": f"Spotify parse error: {e}"}


async def toggle_spotify_playback(profile_id: str = "default") -> Dict[str, Any]:
    """
    Toggles Spotify playback (Play/Pause) for the specified user profile.
    """
    mgr = ProfileTokenManager(profile_id, "Spotify")
    tokens = mgr.load_tokens()
    if not tokens or "access_token" not in tokens:
        logger.warning(f"Cannot toggle Spotify playback: No Spotify token found for profile {profile_id}")
        return {"status": "error", "message": "Spotify not authorized"}

    access_token = tokens["access_token"]

    # Check current state first
    cur_state = await get_spotify_currently_playing(profile_id)
    is_playing = cur_state.get("is_playing", False)
    target_action = "pause" if is_playing else "play"
    url = f"https://api.spotify.com/v1/me/player/{target_action}"

    headers = {"Authorization": f"Bearer {access_token}", "Content-Length": "0"}

    try:
        async with httpx.AsyncClient() as client:
            resp = await client.put(url, headers=headers, timeout=5.0)
            
            # Handle token expired
            if resp.status_code == 401:
                new_token = await refresh_spotify_token(profile_id)
                if new_token:
                    headers["Authorization"] = f"Bearer {new_token}"
                    resp = await client.put(url, headers=headers, timeout=5.0)

            if resp.status_code in [200, 204]:
                new_is_playing = not is_playing
                updated_state = dict(cur_state)
                updated_state.pop("error", None)
                updated_state.pop("rate_limited", None)
                updated_state["is_playing"] = new_is_playing
                logger.info(f"Successfully triggered Spotify {target_action} for profile {profile_id}")
                return {
                    "status": "success",
                    "action": target_action,
                    "is_playing": new_is_playing,
                    "state": updated_state,
                }
            else:
                logger.warning(f"Spotify {target_action} API returned status {resp.status_code}: {resp.text}")
                return {"status": "error", "message": f"Spotify API error: {resp.status_code}"}
    except Exception as e:
        logger.error(f"Failed to toggle Spotify playback: {e}")
        return {"status": "error", "message": str(e)}


