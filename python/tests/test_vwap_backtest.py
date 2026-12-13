"""Runnable check for the session-VWAP backtest. Run: python python/tests/test_vwap_backtest.py"""

import datetime as dt
import sys
from pathlib import Path

import polars as pl

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from nexus_research.backtest import SimpleBacktester
from nexus_research.costs import EquityIntradayCosts

IST = dt.timezone(dt.timedelta(hours=5, minutes=30))


def _ns(hour: int, minute: int) -> int:
    when = dt.datetime(2024, 1, 2, hour, minute, tzinfo=IST)
    return int(when.timestamp() * 1_000_000_000)


def _bars():
    rows = []
    for minute in range(15, 30):
        rows.append({"timestamp_ns": _ns(9, minute), "open": 100.0, "high": 100.0, "low": 100.0, "close": 100.0, "volume": 1})
    rows.append({"timestamp_ns": _ns(9, 30), "open": 110.0, "high": 110.0, "low": 110.0, "close": 110.0, "volume": 1})
    for offset in range(1, 11):
        minute = 30 + offset
        rows.append({"timestamp_ns": _ns(9, minute), "open": 120.0, "high": 120.0, "low": 120.0, "close": 120.0, "volume": 100})
    rows.append({"timestamp_ns": _ns(9, 41), "open": 115.0, "high": 115.0, "low": 115.0, "close": 115.0, "volume": 1})
    return pl.DataFrame(rows)


def main() -> None:
    zero = EquityIntradayCosts(slippage_bps=0.0, brokerage_rate=0.0, brokerage_cap_inr=0.0,
                               stt_sell_rate=0.0, exchange_rate=0.0, sebi_rate=0.0,
                               stamp_buy_rate=0.0, gst_rate=0.0)
    gross = SimpleBacktester().run_vwap_session(_bars(), quantity=10, costs=zero)
    assert gross.total_pnl > 0, gross
    assert any(t.side == "BUY" for t in gross.trades)
    assert any(t.side == "SELL" for t in gross.trades)

    net = SimpleBacktester().run_vwap_session(_bars(), quantity=10, costs=EquityIntradayCosts())
    assert net.charges > 0, net
    assert net.total_pnl < gross.total_pnl
    print("All VWAP backtest checks passed.")
    print(f"gross={gross.total_pnl:.2f} net={net.total_pnl:.2f} charges={net.charges:.2f}")


if __name__ == "__main__":
    main()
