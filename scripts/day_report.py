#!/usr/bin/env python3
"""Write a one-page day report from the config, the engine log, and Parquet bars.

    python scripts/day_report.py
    python scripts/day_report.py --date 2026-12-14

The report is saved to reports/YYYY-MM-DD.html. Instrument ids follow the
order of market_data.subscriptions, which is how the engine assigns them.
"""

from __future__ import annotations

import argparse
import datetime as dt
import html
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python"))

IST = dt.timezone(dt.timedelta(hours=5, minutes=30))

NAMES = {
    "NSE_EQ|INE002A01018": "Reliance",
    "NSE_EQ|INE467B01029": "TCS",
    "NSE_EQ|INE090A01021": "ICICI Bank",
    "NSE_EQ|INE238A01034": "Axis Bank",
    "NSE_EQ|INE155A01022": "Tata Motors",
    "NSE_EQ|INE296A01024": "Bajaj Finance",
    "NSE_INDEX|Nifty 50": "Nifty 50",
    "NSE_INDEX|Nifty Bank": "Nifty Bank",
}


def ist_today() -> str:
    return dt.datetime.now(IST).date().isoformat()


def load_config() -> dict:
    return json.loads((ROOT / "configs" / "nexus_config.json").read_text(encoding="utf-8"))


def last_match(text: str, pattern: str) -> re.Match | None:
    found = None
    for match in re.finditer(pattern, text):
        found = match
    return found


def session_log(date: str) -> str:
    path = ROOT / "logs" / "nexus.log"
    if not path.exists():
        return ""
    lines = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(f"[{date}T"):
            lines.append(line)
    return "\n".join(lines)


def engine_summary(log_text: str) -> list[str]:
    if not log_text.strip():
        return ["No engine log for this date."]
    pnl = last_match(
        log_text,
        r"PnL realised_inr=([-\d.eE]+) unrealised_inr=([-\d.eE]+) net_inr=([-\d.eE]+) open_orders=(\d+) kill_switch=(\w+)",
    )
    telemetry = last_match(
        log_text,
        r"Telemetry: msgs_rx=(\d+) events_decoded=(\d+) orders_submitted=(\d+) orders_filled=(\d+).*realised_pnl_inr=([-\d.eE]+) unrealised_pnl_inr=([-\d.eE]+)",
    )
    rows = []
    if pnl:
        rows.append(
            f"Last mark: realised ₹{float(pnl.group(1)):,.2f}, "
            f"unrealised ₹{float(pnl.group(2)):,.2f}, "
            f"net ₹{float(pnl.group(3)):,.2f}, "
            f"open orders {pnl.group(4)}, kill switch {pnl.group(5)}."
        )
        rows.append("This mark has no brokerage, STT, or slippage.")
    if telemetry:
        rows.append(
            f"Shutdown: {telemetry.group(1)} feed messages, {telemetry.group(2)} decoded, "
            f"{telemetry.group(3)} orders submitted, {telemetry.group(4)} filled, "
            f"realised ₹{float(telemetry.group(5)):,.2f}, "
            f"unrealised ₹{float(telemetry.group(6)):,.2f}."
        )
    if not rows:
        rows.append("The log has activity, but no P&L line yet. Stop the engine with Ctrl+C after the session.")
    return rows


def _resolve_backtest_qty(bars, cfg_qty: int, target_notional_inr: float = 38000.0) -> int:
    if cfg_qty > 0:
        return cfg_qty
    first_close = 0.0
    if hasattr(bars, "columns") and "close" in bars.columns and len(bars) > 0:
        first_close = float(bars["close"][0])
    elif hasattr(bars, "iloc") and len(bars) > 0:
        first_close = float(bars.iloc[0]["close"])
    if first_close > 0.0:
        return max(1, int(target_notional_inr / first_close))
    return 10


def bar_results(cfg: dict, date: str) -> list[str]:
    from nexus_research.backtest import SimpleBacktester
    from nexus_research.data_loader import ParquetDataLoader

    interval = int(cfg["market_data"].get("synthetic_bar_interval_seconds", 60))
    cfg_qty = int(cfg["strategy"].get("order_quantity", 10))
    loader = ParquetDataLoader(str(ROOT / "data"))
    backtester = SimpleBacktester()
    lines = []
    for index, key in enumerate(cfg["market_data"]["subscriptions"], start=1):
        name = NAMES.get(key, key)
        try:
            bars = loader.load_bars(index, interval, date)
        except FileNotFoundError:
            lines.append(f"{name} ({key}, id {index}): no bar file yet.")
            continue
        effective_qty = _resolve_backtest_qty(bars, cfg_qty, target_notional_inr=38000.0)
        result = backtester.run_vwap_session(bars, quantity=effective_qty)
        lines.append(
            f"{name} ({key}, id {index}, qty {effective_qty}): after-cost P&L ₹{result.total_pnl:,.2f}, "
            f"charges ₹{result.charges:,.2f}, trades {result.total_trades}, "
            f"win rate {result.win_rate:.0%}, max drawdown {result.max_drawdown:.2%}."
        )
    return lines


def _items(lines: list[str]) -> str:
    return "\n".join(f"<li>{html.escape(line)}</li>" for line in lines)


def build_report(date: str) -> str:
    cfg = load_config()
    strategy = cfg.get("strategy", {})
    subscriptions = cfg["market_data"]["subscriptions"]
    targets = []
    for key in subscriptions:
        name = NAMES.get(key, key)
        kind = "cash MIS, paper-filled" if key.startswith("NSE_EQ|") else "index feed only; a cash order cannot trade this"
        targets.append(f"{name} — {key} ({kind})")

    raw_qty = int(strategy.get("order_quantity", 10))
    qty_label = "dynamic (~₹38,000 notional)" if raw_qty == 0 else str(raw_qty)
    summary = (
        f"Strategy {strategy.get('name', 'vwap_session')}, "
        f"quantity {qty_label}, "
        f"session {strategy.get('session_open', '09:15')}–{strategy.get('flatten_time', '15:10')} IST, "
        f"bars {cfg['market_data'].get('synthetic_bar_interval_seconds', 60)}s."
    )
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>NEXUS day report {html.escape(date)}</title>
  <style>
    body {{ font-family: Georgia, serif; max-width: 42rem; margin: 2.5rem auto; padding: 0 1.25rem; color: #1c1917; background: #fafaf9; }}
    h1 {{ font-size: 1.6rem; margin-bottom: 0.25rem; }}
    h2 {{ font-size: 1.05rem; margin-top: 1.75rem; }}
    p, li {{ line-height: 1.45; }}
    .meta {{ color: #44403c; }}
  </style>
</head>
<body>
  <h1>NEXUS day report {html.escape(date)}</h1>
  <p class="meta">{html.escape(summary)}</p>
  <h2>Targets</h2>
  <p>The engine runs the same strategy on every subscribed key. It does not pick a single name.</p>
  <ol>
    {_items(targets)}
  </ol>
  <h2>Engine P&amp;L</h2>
  <ul>
    {_items(engine_summary(session_log(date)))}
  </ul>
  <h2>After-cost backtest on recorded bars</h2>
  <ul>
    {_items(bar_results(cfg, date))}
  </ul>
</body>
</html>
"""


def main() -> None:
    parser = argparse.ArgumentParser(description="Write the NEXUS day report")
    parser.add_argument("--date", default=ist_today(), help="Session date YYYY-MM-DD in IST")
    args = parser.parse_args()
    out_dir = ROOT / "reports"
    out_dir.mkdir(exist_ok=True)
    out_path = out_dir / f"{args.date}.html"
    out_path.write_text(build_report(args.date), encoding="utf-8")
    markdown = out_dir / f"{args.date}.md"
    if markdown.exists():
        markdown.unlink()
    print(f"Wrote {out_path}")


if __name__ == "__main__":
    main()
