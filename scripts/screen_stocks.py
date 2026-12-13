#!/usr/bin/env python3
"""Rank a liquid NSE universe and write an HTML research screen.

    python scripts/screen_stocks.py
    python scripts/screen_stocks.py --top 8

The report is saved to reports/screen-YYYY-MM-DD.html. It does not change the
engine config and it does not place orders.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python"))

from nexus_research.screener import fetch_benchmark, fetch_inputs, forward_check, rank_stocks, render_html
from nexus_research.universe import UNIVERSE

IST = dt.timezone(dt.timedelta(hours=5, minutes=30))


def subscribed_keys() -> set[str]:
    path = ROOT / "configs" / "nexus_config.json"
    if not path.exists():
        path = ROOT / "configs" / "nexus_config.example.json"
    if not path.exists():
        return set()
    cfg = json.loads(path.read_text(encoding="utf-8"))
    return set(cfg.get("market_data", {}).get("subscriptions", []))


def main() -> None:
    parser = argparse.ArgumentParser(description="Write the NEXUS stock research screen")
    parser.add_argument("--top", type=int, default=8, help="How many names to show")
    parser.add_argument("--date", default="", help="Report date YYYY-MM-DD, default today IST")
    args = parser.parse_args()
    as_of = args.date or dt.datetime.now(IST).date().isoformat()
    inputs = fetch_inputs(UNIVERSE)
    ranked = rank_stocks(inputs, subscribed_keys())
    checked = forward_check(inputs, benchmark=fetch_benchmark())
    out_dir = ROOT / "reports"
    out_dir.mkdir(exist_ok=True)
    out_path = out_dir / f"screen-{as_of}.html"
    out_path.write_text(render_html(ranked, as_of, top=args.top, forward=checked), encoding="utf-8")
    print(f"Wrote {out_path}")
    for index, item in enumerate(ranked[: args.top], start=1):
        print(f"{index}. {item.name.name}  score {item.score:.0f}")
    if checked.top_return is not None:
        print(
            f"Prior top {len(checked.leaders)} later returned {checked.top_return:.0%}; "
            f"the rest returned {checked.rest_return:.0%}"
        )


if __name__ == "__main__":
    main()
