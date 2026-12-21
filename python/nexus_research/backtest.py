"""Event-driven backtesting engine for NEXUS strategies using polars DataFrames."""

from collections import deque
from dataclasses import dataclass
import datetime as dt
from typing import Deque, List, Optional

import numpy as np
import pandas as pd
import polars as pl

from nexus_research.costs import EquityIntradayCosts

IST = dt.timezone(dt.timedelta(hours=5, minutes=30))


@dataclass
class Trade:
    """Represents a single executed trade."""
    timestamp: int
    side: str
    price: float
    quantity: int
    pnl: float = 0.0


@dataclass
class BacktestResult:
    """Aggregated results from a completed backtest run."""
    trades: List[Trade]
    total_pnl: float
    sharpe_ratio: float
    max_drawdown: float
    win_rate: float
    total_trades: int
    charges: float = 0.0


class SimpleBacktester:
    """Event-driven backtester for NEXUS strategies using polars DataFrames."""

    def __init__(self, initial_capital: float = 10_000.0) -> None:
        self.capital = initial_capital
        self.trades: List[Trade] = []
        self.position: int = 0
        self.avg_cost: float = 0.0

    def run_ema_crossover(
        self,
        bars_df: pl.DataFrame,
        fast: int = 9,
        slow: int = 21,
    ) -> BacktestResult:
        """EMA crossover strategy backtest on OHLCV bars."""
        df = bars_df.to_pandas()
        df['ema_fast'] = df['close'].ewm(span=fast, adjust=False).mean()
        df['ema_slow'] = df['close'].ewm(span=slow, adjust=False).mean()
        df['signal'] = 0
        df.loc[df['ema_fast'] > df['ema_slow'], 'signal'] = 1
        df.loc[df['ema_fast'] < df['ema_slow'], 'signal'] = -1
        df['position_change'] = df['signal'].diff()

        trades: List[Trade] = []
        position: int = 0
        avg_cost: float = 0.0
        total_pnl: float = 0.0

        for _, row in df.iterrows():
            if row['position_change'] > 0 and position == 0:
                position = 100
                avg_cost = row['close']
                trades.append(Trade(int(row.get('timestamp_ns', 0)), 'BUY', row['close'], 100))
            elif row['position_change'] < 0 and position > 0:
                pnl = (row['close'] - avg_cost) * position
                trades.append(Trade(int(row.get('timestamp_ns', 0)), 'SELL', row['close'], position, pnl))
                total_pnl += pnl
                position = 0

        win_trades = [t for t in trades if t.pnl > 0]
        win_rate = len(win_trades) / len(trades) if trades else 0.0

        returns = df['close'].pct_change().dropna()
        sharpe = (returns.mean() / returns.std() * np.sqrt(252)) if returns.std() > 0 else 0.0

        cum = (1 + returns).cumprod()
        max_drawdown = float(((cum - cum.cummax()) / cum.cummax()).min()) if len(cum) > 0 else 0.0

        return BacktestResult(trades, total_pnl, sharpe, max_drawdown, win_rate, len(trades))

    def run_vwap_session(
        self,
        bars_df: pl.DataFrame,
        quantity: int = 0,
        opening_range_minutes: int = 15,
        session_open: str = "09:15",
        flatten_time: str = "15:10",
        target_notional_inr: float = 38_000.0,
        costs: Optional[EquityIntradayCosts] = None,
    ) -> BacktestResult:
        """Session VWAP ORB + Volume Surge + Two-Tier Trailing Stop backtest.

        Matches the upgraded C++ VwapSessionStrategy rules:
        - When quantity == 0, sizes each trade dynamically to ~target_notional_inr (₹38,000).
        - Requires >= 1.25x average volume of prior bars and a 0.05% ORB breakout buffer.
        - Caps entries at 2 trades/day with a 3-bar cooldown and 13:15 IST entry cutoff.
        - Applies -0.40% initial SL, locking entry ± 0.20% fees at +0.60% gain (0.45% trail),
          and tightening to a 0.30% trail above +0.80% gain.
        """
        cost_model = costs if costs is not None else EquityIntradayCosts()
        frame = bars_df.to_pandas().reset_index(drop=True)
        open_minute = _hhmm_to_minutes(session_open)
        flatten_minute = _hhmm_to_minutes(flatten_time)
        range_end = open_minute + opening_range_minutes
        last_entry_minute = flatten_minute - 115  # 15:10 - 115m = 13:15 IST
        use_dynamic_sizing = (quantity == 0)

        trades: List[Trade] = []
        position = 0
        avg_cost = 0.0
        entry_fee = 0.0
        total_pnl = 0.0
        total_charges = 0.0

        session_date = None
        saw_open = False
        or_ready = False
        have_range = False
        or_high = 0.0
        or_low = 0.0
        cum_pv = 0.0
        cum_vol = 0.0

        entry_price = 0.0
        peak_price = 0.0
        trailing_active = False
        trades_today = 0
        bars_since_exit = 999
        recent_volumes: Deque[float] = deque(maxlen=10)

        equity: List[float] = []
        equity_dates: List[dt.date] = []

        def apply_fill(side: str, qty: int, raw_price: float, ts_ns: int, is_exit: bool) -> None:
            nonlocal position, avg_cost, entry_fee, total_pnl, total_charges
            px = cost_model.execution_price(raw_price, side)
            fee = cost_model.order_charges(side, px, qty)
            total_charges += fee
            total_pnl -= fee
            signed = qty if side == "BUY" else -qty

            if position == 0 or (position > 0 and signed > 0) or (position < 0 and signed < 0):
                abs_old = abs(position)
                abs_new = abs_old + qty
                avg_cost = (avg_cost * abs_old + px * qty) / abs_new
                entry_fee += fee
                position += signed
                trades.append(Trade(ts_ns, side, px, qty, 0.0))
            else:
                closed = min(abs(position), qty)
                realized = (px - avg_cost) * closed if position > 0 else (avg_cost - px) * closed
                allocated_entry_fee = entry_fee * (closed / abs(position))
                entry_fee -= allocated_entry_fee
                total_pnl += realized
                trip_net = realized - fee - allocated_entry_fee
                position += signed
                if position == 0:
                    avg_cost = 0.0
                elif abs(signed) > closed:
                    avg_cost = px
                    entry_fee = 0.0
                trades.append(Trade(ts_ns, side, px, qty, trip_net if is_exit else 0.0))

        for _, row in frame.iterrows():
            ts = int(row.get("timestamp_ns", 0))
            when = dt.datetime.fromtimestamp(ts / 1e9, tz=IST)
            minute = when.hour * 60 + when.minute
            high = float(row["high"]) if "high" in row and pd.notna(row["high"]) else float(row["close"])
            low = float(row["low"]) if "low" in row and pd.notna(row["low"]) else float(row["close"])
            close = float(row["close"])
            raw_vol = float(row["volume"]) if "volume" in row and pd.notna(row["volume"]) else 0.0

            # Skip zero-volume index bars (e.g., Nifty 50 feed)
            if raw_vol <= 0.0 or close <= 0.0:
                continue

            if session_date != when.date():
                session_date = when.date()
                saw_open = False
                or_ready = False
                have_range = False
                or_high = 0.0
                or_low = 0.0
                cum_pv = 0.0
                cum_vol = 0.0
                entry_price = 0.0
                peak_price = 0.0
                trailing_active = False
                trades_today = 0
                bars_since_exit = 999
                recent_volumes.clear()

            typical = (high + low + close) / 3.0
            cum_pv += typical * raw_vol
            cum_vol += raw_vol
            vwap = cum_pv / cum_vol

            if open_minute <= minute < range_end:
                saw_open = True
                if not have_range:
                    or_high = high
                    or_low = low
                    have_range = True
                else:
                    or_high = max(or_high, high)
                    or_low = min(or_low, low)
            if saw_open and minute >= range_end:
                or_ready = True

            recent_volumes.append(raw_vol)

            if or_ready:
                flatten = minute >= flatten_minute
                can_enter = (
                    (minute >= range_end)
                    and (minute <= last_entry_minute)
                    and (trades_today < 2)
                    and (bars_since_exit >= 3)
                )

                if position == 0:
                    bars_since_exit += 1
                    if can_enter:
                        trade_qty = max(1, int(target_notional_inr / close)) if use_dynamic_sizing else quantity
                        vol_confirmed = True
                        if use_dynamic_sizing and len(recent_volumes) >= 4:
                            prior = list(recent_volumes)[:-1]
                            avg_vol = sum(prior) / len(prior)
                            if avg_vol > 0.0 and raw_vol < avg_vol * 1.25:
                                vol_confirmed = False

                        if vol_confirmed and close > vwap and close > or_high * 1.0005:
                            apply_fill("BUY", trade_qty, close, ts, False)
                            entry_price = close
                            peak_price = close
                            trailing_active = False
                            trades_today += 1
                        elif vol_confirmed and close < vwap and close < or_low * 0.9995:
                            apply_fill("SELL", trade_qty, close, ts, False)
                            entry_price = close
                            peak_price = close
                            trailing_active = False
                            trades_today += 1

                elif position > 0:
                    if entry_price > 0.0:
                        peak_price = max(peak_price, high)
                        if peak_price >= entry_price * 1.0060:
                            trailing_active = True

                    active_stop = entry_price * (1.0 - 0.0040)
                    if trailing_active:
                        tier2 = peak_price >= entry_price * 1.0080
                        trail_pct = 0.0030 if tier2 else 0.0045
                        active_stop = max(entry_price * 1.0020, peak_price * (1.0 - trail_pct))

                    hit_stop = use_dynamic_sizing and (entry_price > 0.0) and (close <= active_stop)
                    if flatten or hit_stop or close < vwap:
                        apply_fill("SELL", position, close, ts, True)
                        bars_since_exit = 0
                        trailing_active = False

                elif position < 0:
                    if entry_price > 0.0:
                        peak_price = min(peak_price, low) if peak_price > 0.0 else low
                        if peak_price <= entry_price * (1.0 - 0.0060):
                            trailing_active = True

                    active_stop = entry_price * (1.0 + 0.0040)
                    if trailing_active:
                        tier2 = peak_price <= entry_price * (1.0 - 0.0080)
                        trail_pct = 0.0030 if tier2 else 0.0045
                        active_stop = min(entry_price * (1.0 - 0.0020), peak_price * (1.0 + trail_pct))

                    hit_stop = use_dynamic_sizing and (entry_price > 0.0) and (close >= active_stop)
                    if flatten or hit_stop or close > vwap:
                        apply_fill("BUY", -position, close, ts, True)
                        bars_since_exit = 0
                        trailing_active = False

            unreal = 0.0
            if position > 0:
                unreal = (close - avg_cost) * position
            elif position < 0:
                unreal = (avg_cost - close) * abs(position)
            equity.append(self.capital + total_pnl + unreal)
            equity_dates.append(when.date())

        wins = [t for t in trades if t.pnl > 0]
        closers = [t for t in trades if t.pnl != 0.0]
        win_rate = len(wins) / len(closers) if closers else 0.0
        sharpe = _daily_sharpe(equity, equity_dates)
        drawdown = _max_drawdown(equity)
        return BacktestResult(trades, total_pnl, sharpe, drawdown, win_rate, len(closers), total_charges)

    def print_summary(self, result: BacktestResult) -> None:
        """Pretty-print a BacktestResult to stdout."""
        print("=== NEXUS Backtest Results ===")
        print(f"Total Trades:   {result.total_trades}")
        print(f"Total PnL:     ₹{result.total_pnl:,.2f}")
        print(f"Win Rate:       {result.win_rate:.1%}")
        print(f"Sharpe Ratio:   {result.sharpe_ratio:.3f}")
        print(f"Max Drawdown:   {result.max_drawdown:.2%}")
        print(f"Charges:       ₹{result.charges:,.2f}")


def _hhmm_to_minutes(text: str) -> int:
    hour, minute = text.split(":")
    return int(hour) * 60 + int(minute)


def _max_drawdown(equity: List[float]) -> float:
    if not equity:
        return 0.0
    peak = equity[0]
    worst = 0.0
    for value in equity:
        peak = max(peak, value)
        if peak > 0:
            worst = min(worst, (value - peak) / peak)
    return float(worst)


def _daily_sharpe(equity: List[float], dates: List[dt.date]) -> float:
    if len(equity) < 2:
        return 0.0
    last_by_day = {}
    for value, day in zip(equity, dates):
        last_by_day[day] = value
    curve = list(last_by_day.values())
    if len(curve) < 2:
        return 0.0
    rets = np.diff(curve) / np.where(np.array(curve[:-1]) == 0, 1.0, np.array(curve[:-1]))
    if rets.std() < 1e-12:
        return 0.0
    return float((rets.mean() / rets.std()) * np.sqrt(252))
