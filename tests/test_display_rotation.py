"""
Unit tests for Screen Auto-Rotate configuration, clamping, and MQTT push.
"""

import os
import sys
import unittest
from unittest.mock import patch
from fastapi.testclient import TestClient

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BACKEND_DIR = os.path.join(REPO_ROOT, "backend")
if BACKEND_DIR not in sys.path:
    sys.path.insert(0, BACKEND_DIR)
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from app.services.google_auth import normalize_screen_rotation, DEFAULT_SCREEN_ROTATION
from app.main import app


class TestScreenRotationConfig(unittest.TestCase):
    def setUp(self):
        self.client = TestClient(app)

    def test_defaults_and_clamping(self):
        self.assertEqual(normalize_screen_rotation(None), DEFAULT_SCREEN_ROTATION)

        clamped = normalize_screen_rotation({
            "enabled": False,
            "interval_secs": 3,       # below min 15
            "idle_pause_secs": 99999, # above max 3600
            "pages": [4, 0, 99, -1, 0, 1],
            "skip_idle_spotify": False,
        })
        self.assertFalse(clamped["enabled"])
        self.assertEqual(clamped["interval_secs"], 15)
        self.assertEqual(clamped["idle_pause_secs"], 3600)
        self.assertEqual(clamped["pages"], [0, 1, 4])
        self.assertFalse(clamped["skip_idle_spotify"])

    @patch("app.main.save_profile_settings")
    @patch("app.main.load_profile_settings", return_value={})
    @patch("app.main.load_device_mappings", return_value={"AA:BB:CC:DD:EE:FF": {"profile_id": "default"}})
    @patch("app.main.mqtt_service.publish")
    def test_post_rotation_saves_and_publishes_retained_mqtt(
        self, mock_pub, _mock_map, _mock_load, mock_save
    ):
        resp = self.client.post("/api/v1/profile/rotation", json={
            "profile_id": "default",
            "enabled": True,
            "interval_secs": 180,
            "idle_pause_secs": 600,
            "pages": [0, 1, 4],
            "skip_idle_spotify": True,
        })
        self.assertEqual(resp.status_code, 200)
        body = resp.json()
        self.assertEqual(body["status"], "success")
        self.assertEqual(body["screen_rotation"]["interval_secs"], 180)
        self.assertEqual(body["screen_rotation"]["idle_pause_secs"], 600)
        self.assertEqual(body["screen_rotation"]["pages"], [0, 1, 4])

        mock_save.assert_called_once()
        topics = [call.args[0] for call in mock_pub.call_args_list]
        self.assertIn("auradeck/device/AA:BB:CC:DD:EE:FF/display_config", topics)
        self.assertIn("auradeck/display_config", topics)


if __name__ == "__main__":
    unittest.main()
