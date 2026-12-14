"""
Unit tests for GCP Billing service (BigQuery export discovery, query parsing, and fallback).
"""

import unittest
import os
import sys
from datetime import datetime, timedelta

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BACKEND_DIR = os.path.join(REPO_ROOT, "backend")
if BACKEND_DIR not in sys.path:
    sys.path.insert(0, BACKEND_DIR)
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from app.services.gcp_billing import (
    _parse_bigquery_billing_rows,
    _compile_project_billing_from_records,
    _compile_billing_account_and_projects,
    _generate_fallback_project
)


class TestGcpBillingService(unittest.TestCase):
    def test_parse_bigquery_billing_rows(self):
        sample_bq_response = {
            "schema": {
                "fields": [
                    {"name": "usage_date", "type": "DATE"},
                    {"name": "service_name", "type": "STRING"},
                    {"name": "currency", "type": "STRING"},
                    {"name": "gross_cost", "type": "FLOAT"},
                    {"name": "credits", "type": "FLOAT"},
                    {"name": "net_cost", "type": "FLOAT"}
                ]
            },
            "rows": [
                {
                    "f": [
                        {"v": "2026-11-08"},
                        {"v": "Generative Language API"},
                        {"v": "THB"},
                        {"v": "38.0"},
                        {"v": "-10.0"},
                        {"v": "28.0"}
                    ]
                },
                {
                    "f": [
                        {"v": "2026-11-15"},
                        {"v": "Compute Engine"},
                        {"v": "THB"},
                        {"v": "15.0"},
                        {"v": "0.0"},
                        {"v": "15.0"}
                    ]
                }
            ]
        }
        records = _parse_bigquery_billing_rows(sample_bq_response)
        self.assertEqual(len(records), 2)
        self.assertEqual(records[0]["usage_date"], "2026-11-08")
        self.assertEqual(records[0]["service_name"], "Generative Language API")
        self.assertEqual(records[0]["gross_cost"], 38.0)
        self.assertEqual(records[0]["credits"], -10.0)
        self.assertEqual(records[0]["net_cost"], 28.0)
        self.assertEqual(records[0]["currency"], "THB")

    def test_compile_project_billing_from_records(self):
        now = datetime.now()
        d1 = now.strftime("%Y-%m-%d")
        d2 = (now - timedelta(days=1)).strftime("%Y-%m-%d")

        records = [
            {
                "usage_date": d1,
                "service_name": "Generative Language API",
                "currency": "THB",
                "gross_cost": 50.0,
                "credits": -20.0,
                "net_cost": 30.0
            },
            {
                "usage_date": d2,
                "service_name": "Compute Engine",
                "currency": "THB",
                "gross_cost": 30.0,
                "credits": -5.0,
                "net_cost": 25.0
            }
        ]
        result = _compile_project_billing_from_records("trailhub-main", "TrailHub", records, default_currency="THB")
        self.assertEqual(result["project_id"], "trailhub-main")
        self.assertEqual(result["project_name"], "TrailHub")
        self.assertEqual(result["currency"], "THB")
        self.assertEqual(result["cost_mtd"], 55.0)
        self.assertEqual(result["gross_cost_mtd"], 80.0)
        self.assertEqual(result["savings_mtd"], 25.0)
        self.assertTrue(result["is_live"])
        self.assertEqual(len(result["daily_costs"]), 14)
        self.assertEqual(len(result["service_breakdown"]), 2)
        self.assertEqual(result["service_breakdown"][0]["service"], "Generative Language API")
        self.assertEqual(result["service_breakdown"][0]["cost"], 30.0)

    def test_cross_day_credits_offset_service_spend(self):
        """Free Tier / promotional credits landing on a separate day must offset positive usage."""
        fixed_now = datetime(2026, 12, 14, 12, 0, 0)
        records = [
            {
                "usage_date": "2026-12-10",
                "invoice_month": "202612",
                "service_name": "Cloud Run",
                "currency": "THB",
                "gross_cost": 47.45,
                "credits": 0.0,
                "net_cost": 47.45,
            },
            {
                "usage_date": "2026-12-11",
                "invoice_month": "202612",
                "service_name": "Cloud Run",
                "currency": "THB",
                "gross_cost": 0.0,
                "credits": -47.39,
                "net_cost": -47.39,
            },
            {
                "usage_date": "2026-12-12",
                "invoice_month": "202612",
                "service_name": "Gemini API",
                "currency": "THB",
                "gross_cost": 2.03,
                "credits": 0.0,
                "net_cost": 2.03,
            },
            {
                "usage_date": "2026-12-12",
                "invoice_month": "202612",
                "service_name": "Cloud Interconnect",
                "currency": "THB",
                "gross_cost": 2.90,
                "credits": 0.0,
                "net_cost": 2.90,
            },
        ]
        result = _compile_project_billing_from_records(
            "trailhub-main", "TrailHub", records, default_currency="THB", now=fixed_now
        )
        self.assertEqual(result["cost_mtd"], 4.99)
        self.assertEqual(result["service_breakdown"][0]["service"], "Cloud Interconnect")
        self.assertEqual(result["service_breakdown"][1]["service"], "Gemini API")
        self.assertEqual(result["service_breakdown"][2]["service"], "Cloud Run")
        self.assertEqual(result["service_breakdown"][2]["cost"], 0.06)

        # Verify stacked daily breakdown "s" on Dec 12 aligns with Top 1/2/3 order
        day12 = next(d for d in result["daily_costs"] if d["date"] == "12/12")
        self.assertIn("s", day12)
        self.assertEqual(day12["cost"], 4.93)
        self.assertEqual(day12["s"][0], 2.90)  # Cloud Interconnect (pattern 0: solid)
        self.assertEqual(day12["s"][1], 2.03)  # Gemini API (pattern 1: 50% checkerboard)

    def test_compile_billing_account_and_projects_subpages(self):
        """Page 1 must be full 'All Billing' followed by per-project sub-pages sorted by spend."""
        fixed_now = datetime(2026, 12, 14, 12, 0, 0)
        records = [
            {
                "usage_date": "2026-12-11",
                "invoice_month": "202612",
                "billing_project_id": "trailhub-main",
                "billing_project_name": "TrailHub",
                "service_name": "Gemini API",
                "currency": "THB",
                "gross_cost": 5.15,
                "credits": 0.0,
                "net_cost": 5.15,
            },
            {
                "usage_date": "2026-12-12",
                "invoice_month": "202612",
                "billing_project_id": "net-shared-vpc",
                "billing_project_name": "Network VPC",
                "service_name": "Cloud Interconnect",
                "currency": "THB",
                "gross_cost": 0.47,
                "credits": 0.0,
                "net_cost": 0.47,
            },
            {
                "usage_date": "2026-12-12",
                "invoice_month": "202612",
                "billing_project_id": "dormant-proj",
                "billing_project_name": "Dormant",
                "service_name": "Cloud Storage",
                "currency": "THB",
                "gross_cost": 0.0,
                "credits": 0.0,
                "net_cost": 0.0,
            },
            # Previous month row (within 10-day window if early month, excluded from Dec MTD)
            {
                "usage_date": "2026-11-30",
                "invoice_month": "202611",
                "billing_project_id": "trailhub-main",
                "billing_project_name": "TrailHub",
                "service_name": "Cloud Run",
                "currency": "THB",
                "gross_cost": 99.0,
                "credits": 0.0,
                "net_cost": 99.0,
            },
        ]
        pages = _compile_billing_account_and_projects(
            "trailhub-main", "TrailHub", records, default_currency="THB", now=fixed_now
        )
        # Should include: [All Billing, TrailHub, Network VPC] (dormant-proj filtered out)
        self.assertEqual(len(pages), 3)
        self.assertEqual(pages[0]["project_name"], "All Billing")
        self.assertEqual(pages[0]["scope"], "billing_account")
        self.assertEqual(pages[0]["cost_mtd"], 5.62)

        self.assertEqual(pages[1]["project_id"], "trailhub-main")
        self.assertEqual(pages[1]["project_name"], "TrailHub")
        self.assertEqual(pages[1]["cost_mtd"], 5.15)

        self.assertEqual(pages[2]["project_id"], "net-shared-vpc")
        self.assertEqual(pages[2]["project_name"], "Network VPC")
        self.assertEqual(pages[2]["cost_mtd"], 0.47)

    def test_fallback_project_structure(self):
        fb = _generate_fallback_project("test-proj", "Test Project", currency="USD")
        self.assertEqual(fb["project_id"], "test-proj")
        self.assertEqual(fb["currency"], "USD")
        self.assertIn("cost_mtd", fb)
        self.assertIn("forecast_end_of_month", fb)
        self.assertEqual(len(fb["daily_costs"]), 14)
        self.assertEqual(len(fb["service_breakdown"]), 4)


if __name__ == "__main__":
    unittest.main()
