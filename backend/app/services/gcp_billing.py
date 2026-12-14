import os
import json
import logging
import random
from datetime import datetime, timedelta, timezone
from typing import Dict, Any, List, Optional
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError
import httpx

from app.config import settings

logger = logging.getLogger("gcp_billing_service")

# Simulated state per project to provide consistent fallback metrics (Rule 3)
_simulated_project_costs: Dict[str, Dict[str, Any]] = {}


def _now_billing_tz() -> datetime:
    """Returns current timestamp in US Pacific Time (GCP Cloud Billing canonical timezone)."""
    try:
        return datetime.now(ZoneInfo("America/Los_Angeles"))
    except ZoneInfoNotFoundError:
        return datetime.now(timezone(timedelta(hours=-8)))


def _get_configured_projects(profile_id: str) -> List[Dict[str, Any]]:
    """
    Scans the profile's dedicated gcp_projects directory and returns metadata for all configured projects.
    """
    gcp_projects_dir = os.path.join(settings.TOKENS_DIR, "profiles", profile_id, "gcp_projects")
    projects = []

    if os.path.exists(gcp_projects_dir):
        for fname in sorted(os.listdir(gcp_projects_dir)):
            if fname.endswith(".json"):
                path = os.path.join(gcp_projects_dir, fname)
                try:
                    with open(path, "r", encoding="utf-8") as f:
                        key_data = json.load(f)
                    proj_id = key_data.get("project_id", os.path.splitext(fname)[0])
                    proj_name = key_data.get("project_name") or proj_id
                    currency = key_data.get("currency", "THB")
                    projects.append({
                        "project_id": proj_id,
                        "project_name": proj_name,
                        "currency": currency,
                        "key_path": path,
                        "client_email": key_data.get("client_email", "")
                    })
                except Exception as e:
                    logger.error(f"Failed to read project key {fname}: {e}")

    # Fallback to legacy service_account.json if present
    if not projects:
        legacy_path = os.path.join(settings.TOKENS_DIR, "profiles", profile_id, "service_account.json")
        if os.path.exists(legacy_path):
            try:
                with open(legacy_path, "r", encoding="utf-8") as f:
                    key_data = json.load(f)
                proj_id = key_data.get("project_id", "default-gcp-project")
                projects.append({
                    "project_id": proj_id,
                    "project_name": proj_id,
                    "currency": "USD",
                    "key_path": legacy_path,
                    "client_email": key_data.get("client_email", "")
                })
            except Exception:
                pass

    return projects


def _build_daily_costs(base_daily: float, days: int = 14) -> List[Dict[str, Any]]:
    """Generates an array of daily costs for the last N days."""
    now = datetime.now()
    daily_list = []
    for i in range(days - 1, -1, -1):
        d = now - timedelta(days=i)
        factor = 1.0 + (random.uniform(-0.15, 0.18))
        cost = round(max(5.0, base_daily * factor), 2)
        daily_list.append({
            "date": d.strftime("%d/%m"),
            "cost": cost
        })
    return daily_list


def _parse_bigquery_billing_rows(query_response: Dict[str, Any]) -> List[Dict[str, Any]]:
    """Parses standard BigQuery REST API rows into a list of clean dictionaries."""
    fields = [f.get("name") for f in query_response.get("schema", {}).get("fields", [])]
    rows = query_response.get("rows", [])
    records = []
    for r in rows:
        row_dict = {}
        for idx, col in enumerate(r.get("f", [])):
            if idx < len(fields):
                val = col.get("v")
                fname = fields[idx]
                if fname in ("gross_cost", "credits", "net_cost"):
                    try:
                        val = float(val) if val is not None else 0.0
                    except (ValueError, TypeError):
                        val = 0.0
                row_dict[fname] = val
        records.append(row_dict)
    return records


def _compile_project_billing_from_records(
    project_id: str,
    project_name: str,
    records: List[Dict[str, Any]],
    default_currency: str = "THB",
    now: Optional[datetime] = None,
    scope: str = "project",
) -> Dict[str, Any]:
    """Compiles parsed BigQuery records into unified AuraDeck billing telemetry.

    Net cost is accumulated with full signed precision (including negative Free Tier /
    promotional credits that may land on different rows or days) and clamped only AFTER
    summing so service breakdowns and daily bars match Google Cloud Billing Console.
    """
    now = now or _now_billing_tz()
    day_of_month = max(1, now.day)
    if now.month in [1, 3, 5, 7, 8, 10, 12]:
        total_days = 31
    elif now.month == 2:
        total_days = 29 if (now.year % 4 == 0 and (now.year % 100 != 0 or now.year % 400 == 0)) else 28
    else:
        total_days = 30

    first_day_str = now.strftime("%Y-%m-01")
    current_invoice_month = now.strftime("%Y%m")
    currency = default_currency

    mtd_gross = 0.0
    mtd_credits = 0.0
    mtd_net = 0.0
    services_spend: Dict[str, float] = {}

    # Map daily costs by YYYY-MM-DD (signed sum; clamped after aggregation)
    daily_map: Dict[str, float] = {}
    daily_service_map: Dict[str, Dict[str, float]] = {}

    for rec in records:
        rec_date = str(rec.get("usage_date", ""))
        rec_inv_month = rec.get("invoice_month")
        rec_curr = rec.get("currency")
        if rec_curr:
            currency = rec_curr

        net = float(rec.get("net_cost", 0.0))
        gross = float(rec.get("gross_cost", 0.0))
        cred = float(rec.get("credits", 0.0))
        svc = rec.get("service_name") or "Other Services"

        # Month-to-date aggregation: prefer canonical GCP invoice.month when present
        is_current_month = (
            str(rec_inv_month) == current_invoice_month
            if rec_inv_month
            else (rec_date >= first_day_str)
        )
        if is_current_month:
            mtd_gross += gross
            mtd_credits += abs(cred)
            mtd_net += net
            services_spend[svc] = services_spend.get(svc, 0.0) + net

        # Daily spend map (keep signed sum so same-day credits properly offset usage)
        daily_map[rec_date] = daily_map.get(rec_date, 0.0) + net
        day_svcs = daily_service_map.setdefault(rec_date, {})
        day_svcs[svc] = day_svcs.get(svc, 0.0) + net

    mtd_net = round(max(0.0, mtd_net), 2)
    mtd_gross = round(max(0.0, mtd_gross), 2)
    mtd_credits = round(max(0.0, mtd_credits), 2)

    # Forecast calculation (linear run-rate for current month)
    daily_avg = mtd_net / day_of_month if day_of_month > 0 else 0.0
    forecast = round(daily_avg * total_days, 2)
    forecast = max(mtd_net, forecast)

    # Top 4 Services breakdown (clamp AFTER full signed aggregation)
    positive_services = {
        svc_name: round(cost, 2)
        for svc_name, cost in services_spend.items()
        if round(cost, 2) > 0.0
    }
    sorted_services = sorted(positive_services.items(), key=lambda x: x[1], reverse=True)
    total_service_spend = sum(positive_services.values()) if positive_services else 0.0
    service_breakdown = []
    for svc_name, cost in sorted_services[:4]:
        pct = int(round((cost / total_service_spend) * 100)) if total_service_spend > 0 else 0
        service_breakdown.append({
            "service": svc_name,
            "cost": cost,
            "pct": pct
        })

    if not service_breakdown:
        if mtd_net > 0:
            service_breakdown.append({"service": "All Cloud Services", "cost": mtd_net, "pct": 100})
        else:
            service_breakdown.append({"service": "No billable usage", "cost": 0.0, "pct": 0})

    # 14-day daily costs array (aligned to GCP Billing Pacific date) with compact per-service stack "s"
    # Index 0..3 align with service_breakdown[0..3]; optional index 4 = Other services
    top_svc_names = [item["service"] for item in service_breakdown]
    top_svc_set = set(top_svc_names)

    daily_costs = []
    for i in range(13, -1, -1):
        target_dt = now - timedelta(days=i)
        d_key = target_dt.strftime("%Y-%m-%d")
        d_label = target_dt.strftime("%d/%m")
        d_cost = round(max(0.0, daily_map.get(d_key, 0.0)), 2)
        entry: Dict[str, Any] = {
            "date": d_label,
            "cost": d_cost,
        }
        if d_cost > 0.0 and d_key in daily_service_map:
            day_svcs = daily_service_map[d_key]
            # Preserve index alignment 0..3 with service_breakdown, index 4 for Other
            stack = [0.0, 0.0, 0.0, 0.0]
            for idx, svc_name in enumerate(top_svc_names[:4]):
                stack[idx] = round(max(0.0, day_svcs.get(svc_name, 0.0)), 2)
            other_cost = round(
                sum(max(0.0, val) for s_name, val in day_svcs.items() if s_name not in top_svc_set),
                2,
            )
            if other_cost > 0.0:
                stack.append(other_cost)
            # Trim trailing zeros to keep MQTT payload compact
            while stack and stack[-1] <= 0.0:
                stack.pop()
            if stack:
                entry["s"] = stack
        daily_costs.append(entry)

    return {
        "project_id": project_id,
        "project_name": project_name,
        "scope": scope,
        "currency": currency,
        "cost_mtd": mtd_net,
        "gross_cost_mtd": mtd_gross,
        "savings_mtd": mtd_credits,
        "forecast_end_of_month": forecast,
        "day_of_month": day_of_month,
        "total_days_in_month": total_days,
        "service_breakdown": service_breakdown,
        "daily_costs": daily_costs,
        "source": "bigquery_billing_export",
        "is_live": True
    }


def _compile_billing_account_and_projects(
    host_project_id: str,
    host_project_name: str,
    records: List[Dict[str, Any]],
    default_currency: str = "THB",
    max_sub_projects: int = 4,
    now: Optional[datetime] = None,
) -> List[Dict[str, Any]]:
    """Builds Page 1 (full Billing Account total) followed by per-project sub-pages."""
    now = now or _now_billing_tz()

    # Page 1: Full Billing Account summary (all projects + account-level charges)
    overview = _compile_project_billing_from_records(
        project_id=f"{host_project_id}:all",
        project_name="All Billing",
        records=records,
        default_currency=default_currency,
        now=now,
        scope="billing_account",
    )

    # Group rows by billing_project_id for per-project sub-pages
    grouped: Dict[str, List[Dict[str, Any]]] = {}
    project_names: Dict[str, str] = {}
    for rec in records:
        bp_id = rec.get("billing_project_id") or "_unallocated_"
        grouped.setdefault(bp_id, []).append(rec)
        if bp_id not in project_names:
            if bp_id == "_unallocated_":
                project_names[bp_id] = "Account-level"
            elif bp_id == host_project_id and host_project_name and host_project_name != host_project_id:
                project_names[bp_id] = host_project_name
            else:
                project_names[bp_id] = rec.get("billing_project_name") or bp_id

    sub_pages: List[Dict[str, Any]] = []
    for bp_id, bp_records in grouped.items():
        compiled = _compile_project_billing_from_records(
            project_id=bp_id,
            project_name=project_names.get(bp_id, bp_id),
            records=bp_records,
            default_currency=default_currency,
            now=now,
            scope="account_level" if bp_id == "_unallocated_" else "project",
        )
        has_activity = compiled["cost_mtd"] > 0.0 or any(d["cost"] > 0.0 for d in compiled["daily_costs"])
        if has_activity or bp_id == host_project_id:
            sub_pages.append(compiled)

    # Sort sub-pages by MTD spend descending (then 10-day total spend descending)
    sub_pages.sort(
        key=lambda p: (p["cost_mtd"], sum(d["cost"] for d in p["daily_costs"])),
        reverse=True,
    )

    return [overview] + sub_pages[:max_sub_projects]


async def _fetch_bigquery_billing(
    project_id: str,
    project_name: str,
    key_path: str,
    default_currency: str = "THB",
    timeout: float = 8.0,
    seen_tables: Optional[set] = None,
) -> Optional[List[Dict[str, Any]]]:
    """
    Attempts to discover and query the BigQuery billing export table across the entire
    billing account, returning Page 1 (All Billing) plus per-project sub-pages.
    Returns None if the table is not yet created or query fails.
    """
    try:
        from google.oauth2 import service_account
        from google.auth.transport.requests import Request

        scopes = [
            "https://www.googleapis.com/auth/bigquery",
            "https://www.googleapis.com/auth/cloud-platform"
        ]
        creds = service_account.Credentials.from_service_account_file(key_path, scopes=scopes)
        creds.refresh(Request())
        token = creds.token

        candidate_datasets = ["billing_export", "gcp_billing", "billing"]
        found_table = None
        found_dataset = None

        async with httpx.AsyncClient(timeout=timeout) as client:
            headers = {"Authorization": f"Bearer {token}", "Content-Type": "application/json"}

            # 1. Discover table in candidate datasets
            for ds in candidate_datasets:
                tables_url = f"https://bigquery.googleapis.com/bigquery/v2/projects/{project_id}/datasets/{ds}/tables"
                resp = await client.get(tables_url, headers=headers)
                if resp.status_code == 200:
                    tables = resp.json().get("tables", [])
                    for t in tables:
                        t_id = t.get("tableReference", {}).get("tableId", "")
                        if t_id.startswith("gcp_billing_export_v1_"):
                            found_table = t_id
                            found_dataset = ds
                            break
                if found_table:
                    break

            if not found_table:
                logger.debug(f"BigQuery billing export table not yet created in project '{project_id}'")
                return None

            table_fqn = f"{project_id}.{found_dataset}.{found_table}"
            if seen_tables is not None:
                if table_fqn in seen_tables:
                    return []
                seen_tables.add(table_fqn)

            # 2. Query full Billing Account data (all projects + account-level) in GCP Billing PST timezone
            query_sql = f"""
            SELECT
                DATE(usage_start_time, 'America/Los_Angeles') AS usage_date,
                invoice.month AS invoice_month,
                IFNULL(project.id, '_unallocated_') AS billing_project_id,
                IFNULL(project.name, IFNULL(project.id, 'Account-level')) AS billing_project_name,
                IFNULL(service.description, 'Other Services') AS service_name,
                currency,
                SUM(cost) AS gross_cost,
                SUM(IFNULL((SELECT SUM(c.amount) FROM UNNEST(credits) c), 0)) AS credits,
                SUM(cost) + SUM(IFNULL((SELECT SUM(c.amount) FROM UNNEST(credits) c), 0)) AS net_cost
            FROM `{table_fqn}`
            WHERE invoice.month = FORMAT_DATE('%Y%m', CURRENT_DATE('America/Los_Angeles'))
               OR DATE(usage_start_time, 'America/Los_Angeles') >= DATE_SUB(CURRENT_DATE('America/Los_Angeles'), INTERVAL 14 DAY)
            GROUP BY 1, 2, 3, 4, 5, 6
            ORDER BY usage_date ASC
            """
            queries_url = f"https://bigquery.googleapis.com/bigquery/v2/projects/{project_id}/queries"
            body = {
                "query": query_sql,
                "useLegacySql": False,
                "timeoutMs": int(timeout * 1000)
            }
            q_resp = await client.post(queries_url, headers=headers, json=body)
            if q_resp.status_code == 200:
                q_json = q_resp.json()
                records = _parse_bigquery_billing_rows(q_json)
                logger.info(f"✅ Successfully queried {len(records)} live billing records from BigQuery table '{found_table}'")
                return _compile_billing_account_and_projects(
                    host_project_id=project_id,
                    host_project_name=project_name,
                    records=records,
                    default_currency=default_currency,
                )
            else:
                logger.warning(f"BigQuery query failed ({q_resp.status_code}): {q_resp.text}")
                return None
    except Exception as e:
        logger.debug(f"BigQuery billing lookup bypassed for '{project_id}': {e}")
        return None


def _generate_fallback_project(project_id: str, project_name: str, currency: str = "THB", base_mtd: float = 217.0) -> Dict[str, Any]:
    """Generates fallback billing telemetry while BigQuery export is provisioning (Rule 3)."""
    global _simulated_project_costs
    
    now = datetime.now()
    day_of_month = max(1, now.day)
    if now.month in [1, 3, 5, 7, 8, 10, 12]:
        total_days = 31
    elif now.month == 2:
        total_days = 29 if (now.year % 4 == 0 and (now.year % 100 != 0 or now.year % 400 == 0)) else 28
    else:
        total_days = 30

    cache_key = f"{project_id}_{now.strftime('%Y%m')}"
    if cache_key not in _simulated_project_costs:
        _simulated_project_costs[cache_key] = {
            "cost_mtd": base_mtd
        }

    inc = random.choice([0.0, 0.05, 0.15]) if currency == "USD" else random.choice([0.0, 0.5, 1.0])
    current_mtd = round(_simulated_project_costs[cache_key]["cost_mtd"] + inc, 2)
    _simulated_project_costs[cache_key]["cost_mtd"] = current_mtd

    daily_avg = current_mtd / day_of_month
    forecast = round(daily_avg * total_days, 2)

    services = [
        {"service": "Gemini 3.8 & Vertex AI", "pct": 45},
        {"service": "Compute Engine", "pct": 25},
        {"service": "Cloud Run", "pct": 18},
        {"service": "Cloud Storage", "pct": 12}
    ]
    service_breakdown = []
    for s in services:
        s_cost = round((current_mtd * s["pct"]) / 100.0, 2)
        service_breakdown.append({
            "service": s["service"],
            "cost": s_cost,
            "pct": s["pct"]
        })

    daily_costs = _build_daily_costs(base_daily=daily_avg, days=14)
    for d in daily_costs:
        dc = d["cost"]
        if dc > 0:
            d["s"] = [round(dc * s["pct"] / 100.0, 2) for s in services]

    return {
        "project_id": project_id,
        "project_name": project_name,
        "currency": currency,
        "cost_mtd": current_mtd,
        "forecast_end_of_month": forecast,
        "day_of_month": day_of_month,
        "total_days_in_month": total_days,
        "service_breakdown": service_breakdown,
        "daily_costs": daily_costs,
        "source": "pending_export",
        "is_live": False
    }


async def get_gcp_multi_project_billing(profile_id: str = "default") -> Dict[str, Any]:
    """
    Fetches and compiles GCP Cloud Billing metrics for all configured GCP projects.
    Attempts live BigQuery billing export query first, with graceful fallback if table is pending.
    """
    configured = _get_configured_projects(profile_id)

    if not configured:
        projects_data = [
            _generate_fallback_project("auradeck-prod", "AuraDeck Prod", currency="THB", base_mtd=217.0),
            _generate_fallback_project("ml-inference-lab", "ML Inference Lab", currency="USD", base_mtd=12.50)
        ]
    else:
        projects_data = []
        seen_tables: set = set()
        for p in configured:
            p_id = p["project_id"]
            p_name = p["project_name"]
            curr = p.get("currency", "THB")
            key_path = p.get("key_path", "")

            # 1. Try querying live BigQuery export (returns All Billing + per-project sub-pages)
            live_pages = None
            if key_path and os.path.exists(key_path):
                live_pages = await _fetch_bigquery_billing(
                    project_id=p_id,
                    project_name=p_name,
                    key_path=key_path,
                    default_currency=curr,
                    seen_tables=seen_tables,
                )

            # 2. If BigQuery table is live, use real data; otherwise graceful fallback
            if live_pages is not None:
                projects_data.extend(live_pages)
            else:
                base = 217.0 if curr == "THB" else 15.0
                p_billing = _generate_fallback_project(p_id, p_name, currency=curr, base_mtd=base)
                projects_data.append(p_billing)

    return {
        "projects": projects_data,
        "total_projects": len(projects_data),
        "timestamp": datetime.now().isoformat()
    }

