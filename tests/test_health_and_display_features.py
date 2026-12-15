"""
Unit tests for Integration Health Tracker, Quiet Hours, and Pre-Meeting Alert APIs.
"""

import os
import sys
import unittest
from unittest.mock import patch

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BACKEND_DIR = os.path.join(REPO_ROOT, "backend")
if BACKEND_DIR not in sys.path:
    sys.path.insert(0, BACKEND_DIR)
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from fastapi.testclient import TestClient

from app.main import app
from app.services.google_auth import (
    normalize_quiet_hours,
    normalize_meeting_alert,
)
from app.services.health_tracker import (
    record_service_health,
    get_profile_health_summary,
    build_esp32_health_payload,
    should_publish_esp32_health,
    reset_health_state,
)


class TestHealthAndDisplayFeatures(unittest.TestCase):
    def setUp(self):
        reset_health_state()

    def test_health_tracker_states_and_dedup(self):
        record_service_health("test_prof", "google", "error", "invalid_grant")
        record_service_health("test_prof", "spotify", "ok", "Playing")
        record_service_health("test_prof", "ga4", "ok", "Live (1 prop)")
        record_service_health("test_prof", "gcp", "ok", "BigQuery Live")
        record_service_health("test_prof", "antigravity", "ok", "3 models")

        summary = get_profile_health_summary(
            "test_prof", mqtt_connected=True, google_configured=True, spotify_configured=True
        )
        self.assertEqual(summary["overall"], "error")
        self.assertEqual(summary["error_count"], 1)
        self.assertEqual(summary["failed"], ["google"])
        self.assertEqual(summary["services"]["mqtt"]["status"], "ok")
        self.assertEqual(summary["services"]["google"]["status"], "error")
        self.assertEqual(summary["services"]["spotify"]["status"], "ok")

        esp_payload = build_esp32_health_payload(
            "test_prof", mqtt_connected=True, google_configured=True, spotify_configured=True
        )
        self.assertEqual(esp_payload["error_count"], 1)
        self.assertTrue(should_publish_esp32_health("test_prof", esp_payload))
        self.assertFalse(should_publish_esp32_health("test_prof", esp_payload))

        # Recovering Google triggers a fresh publish
        record_service_health("test_prof", "google", "ok", "5 events, 2 tasks")
        esp_payload_ok = build_esp32_health_payload(
            "test_prof", mqtt_connected=True, google_configured=True, spotify_configured=True
        )
        self.assertEqual(esp_payload_ok["error_count"], 0)
        self.assertEqual(esp_payload_ok["overall"], "ok")
        self.assertTrue(should_publish_esp32_health("test_prof", esp_payload_ok))

    def test_normalize_quiet_hours_and_meeting_alert(self):
        qh = normalize_quiet_hours({
            "enabled": True,
            "start": "23:30",
            "end": "99:99",  # invalid -> fallback 07:00
            "wake_idle_mins": 500,  # clamped to 180
            "message": "  Good Night AuraDeck  ",
        })
        self.assertTrue(qh["enabled"])
        self.assertEqual(qh["start"], "23:30")
        self.assertEqual(qh["end"], "07:00")
        self.assertEqual(qh["wake_idle_mins"], 180)
        self.assertEqual(qh["message"], "Good Night AuraDeck")

        ma = normalize_meeting_alert({"enabled": False, "lead_mins": 0})
        self.assertFalse(ma["enabled"])
        self.assertEqual(ma["lead_mins"], 1)

    def test_health_and_display_features_endpoints(self):
        client = TestClient(app)
        res = client.get("/api/v1/health/integrations?profile_id=default")
        self.assertEqual(res.status_code, 200)
        body = res.json()
        self.assertIn("overall", body)
        self.assertIn("services", body)
        self.assertIn("google", body["services"])

        with patch("app.main.save_profile_settings"), patch("app.main.publish_display_rotation_config"):
            post_res = client.post(
                "/api/v1/profile/display-features",
                json={
                    "profile_id": "default",
                    "quiet_hours": {
                        "enabled": True,
                        "start": "22:30",
                        "end": "06:30",
                        "wake_idle_mins": 15,
                        "message": "Sleeping",
                    },
                    "meeting_alert": {
                        "enabled": True,
                        "lead_mins": 10,
                    },
                },
            )
            self.assertEqual(post_res.status_code, 200)
            pdata = post_res.json()
            self.assertEqual(pdata["status"], "success")
            self.assertTrue(pdata["quiet_hours"]["enabled"])
            self.assertEqual(pdata["quiet_hours"]["start"], "22:30")
            self.assertEqual(pdata["meeting_alert"]["lead_mins"], 10)


if __name__ == "__main__":
    unittest.main()
