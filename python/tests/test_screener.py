"""Research-screen checks. Run: python python/tests/test_screener.py"""

import sys
from pathlib import Path

import numpy as np
import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from nexus_research.screener import StockInput, forward_check, news_view, rank_stocks, render_html
from nexus_research.universe import UniverseName


def _history(daily_return: float, sessions: int = 260) -> pd.DataFrame:
    dates = pd.bdate_range("2024-01-02", periods=sessions)
    close = 100 * np.cumprod(np.repeat(1 + daily_return, sessions))
    volume = np.full(sessions, 1_000_000.0)
    volume[-20:] = 1_600_000.0
    return pd.DataFrame({"close": close, "volume": volume}, index=dates)


def test_positive_name_ranks_above_weak_name() -> None:
    strong = StockInput(
        name=UniverseName("STRONG.NS", "Strong Co", "industrial", "NSE_EQ|STRONG"),
        history=_history(0.0015),
        fundamentals={
            "revenue_growth": 0.18,
            "earnings_growth": 0.22,
            "profit_margin": 0.20,
            "return_on_equity": 0.19,
            "debt_to_equity": 0.30,
        },
        headlines=["Company beats estimates and raises guidance on record profit"],
    )
    weak = StockInput(
        name=UniverseName("WEAK.NS", "Weak Co", "industrial", "NSE_EQ|WEAK"),
        history=_history(-0.0012),
        fundamentals={
            "revenue_growth": -0.08,
            "earnings_growth": -0.15,
            "profit_margin": 0.02,
            "return_on_equity": 0.03,
            "debt_to_equity": 2.5,
        },
        headlines=["Fraud probe and profit warning follow a downgrade"],
    )
    ranked = rank_stocks([weak, strong], subscribed={"NSE_EQ|WEAK"})
    assert ranked[0].name.name == "Strong Co"
    assert ranked[0].score > ranked[1].score
    assert ranked[0].already_subscribed is False
    assert ranked[1].already_subscribed is True
    assert ranked[0].growth is not None and ranked[0].growth > 0
    page = render_html(ranked, "2026-12-13", top=2)
    assert "Strong Co" in page
    assert "not a forecast" in page
    assert "not in the engine yet" in page


def test_missing_fundamentals_still_rank() -> None:
    only_price = StockInput(
        name=UniverseName("PRICE.NS", "Price Only", "technology"),
        history=_history(0.0004),
    )
    ranked = rank_stocks([only_price])
    assert len(ranked) == 1
    assert ranked[0].fundamentals.score is None
    assert ranked[0].score > 0


def test_name_without_prices_is_left_out() -> None:
    gone = StockInput(
        name=UniverseName("GONE.NS", "Gone Co", "auto"),
        history=pd.DataFrame(columns=["close", "volume"]),
        headlines=["Company reports record profit"],
    )
    assert rank_stocks([gone]) == []


def _staged(first_daily: float, second_daily: float, first_n: int = 230, second_n: int = 126) -> pd.DataFrame:
    dates = pd.bdate_range("2023-01-02", periods=first_n + second_n)
    change = np.array([first_daily] * first_n + [second_daily] * second_n)
    close = 100 * np.cumprod(1 + change)
    return pd.DataFrame({"close": close, "volume": 1_000_000.0}, index=dates)


def test_forward_check_uses_only_prices_known_then() -> None:
    past_winner = StockInput(
        name=UniverseName("PAST.NS", "Past Winner", "industrial"),
        history=_staged(0.002, -0.002),
        fundamentals={"revenue_growth": 0.40},
        headlines=["Company beats estimates and raises guidance"],
    )
    later_winner = StockInput(
        name=UniverseName("LATER.NS", "Later Winner", "industrial"),
        history=_staged(-0.001, 0.003),
        fundamentals={"revenue_growth": -0.20},
        headlines=["Fraud probe and profit warning"],
    )
    checked = forward_check([later_winner, past_winner], holdout_sessions=126, top_n=1)
    assert checked.leaders[0][0] == "Past Winner"
    assert checked.top_return is not None and checked.top_return < 0
    assert checked.rest_return is not None and checked.rest_return > checked.top_return
    page = render_html([], "2026-12-13", forward=checked)
    assert "Past Winner" in page
    assert "did not go on to earn more" in page


def test_news_tone() -> None:
    positive = news_view(["Board approves expansion after record profit"])
    negative = news_view(["Regulator opens a fraud investigation"])
    empty = news_view([])
    assert positive.score is not None and positive.score > 0.5
    assert negative.score is not None and negative.score < 0.5
    assert empty.score is None


if __name__ == "__main__":
    test_positive_name_ranks_above_weak_name()
    test_missing_fundamentals_still_rank()
    test_name_without_prices_is_left_out()
    test_forward_check_uses_only_prices_known_then()
    test_news_tone()
    print("screener tests passed")
