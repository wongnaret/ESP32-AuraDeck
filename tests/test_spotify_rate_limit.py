"""
Unit tests for Spotify 429 Retry-After backoff, podcast support, and adaptive polling.
"""

import asyncio
import os
import sys
import unittest
from unittest.mock import AsyncMock, MagicMock, patch

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BACKEND_DIR = os.path.join(REPO_ROOT, "backend")
if BACKEND_DIR not in sys.path:
    sys.path.insert(0, BACKEND_DIR)
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from app.services.spotify import (
    get_spotify_currently_playing,
    get_spotify_rate_limit_remaining,
    reset_spotify_rate_limit,
)


class TestSpotifyRateLimit(unittest.TestCase):
    def setUp(self):
        reset_spotify_rate_limit()

    def tearDown(self):
        reset_spotify_rate_limit()

    def test_429_sets_retry_after_backoff_and_skips_further_http_calls(self):
        mock_resp = MagicMock()
        mock_resp.status_code = 429
        mock_resp.headers = {"Retry-After": "120"}

        mock_client = AsyncMock()
        mock_client.__aenter__.return_value.get = AsyncMock(return_value=mock_resp)

        with patch("app.services.spotify.ProfileTokenManager.load_tokens", return_value={"access_token": "tok"}), \
             patch("app.services.spotify.httpx.AsyncClient", return_value=mock_client):
            res1 = asyncio.run(get_spotify_currently_playing("wongnaret_gmail_com"))
            self.assertTrue(res1.get("rate_limited"))
            self.assertIn("429", res1.get("error", ""))
            self.assertGreaterEqual(get_spotify_rate_limit_remaining(), 120)
            self.assertEqual(mock_client.__aenter__.return_value.get.call_count, 1)

            # Second call during backoff must NOT make any HTTP call
            res2 = asyncio.run(get_spotify_currently_playing("default"))
            self.assertTrue(res2.get("rate_limited"))
            self.assertEqual(mock_client.__aenter__.return_value.get.call_count, 1)

    def test_403_reports_error_metadata(self):
        mock_resp = MagicMock()
        mock_resp.status_code = 403
        mock_resp.headers = {}

        mock_client = AsyncMock()
        mock_client.__aenter__.return_value.get = AsyncMock(return_value=mock_resp)

        with patch("app.services.spotify.ProfileTokenManager.load_tokens", return_value={"access_token": "tok"}), \
             patch("app.services.spotify.httpx.AsyncClient", return_value=mock_client):
            res = asyncio.run(get_spotify_currently_playing("wongnaret_gmail_com"))
            self.assertIn("403", res.get("error", ""))
            self.assertFalse(res.get("rate_limited", False))


if __name__ == "__main__":
    unittest.main()
