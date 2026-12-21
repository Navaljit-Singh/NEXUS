"""Rank NSE stocks from history, technicals, fundamentals, and headlines.

The score is a research rank inside a fixed universe. It is not a forecast of
the highest future profit, and it does not send orders.
"""

from __future__ import annotations

import html
import math
from dataclasses import dataclass, field

import numpy as np
import pandas as pd

from nexus_research.universe import UniverseName

POSITIVE = (
    "beat",
    "beats",
    "growth",
    "upgrade",
    "upgraded",
    "record",
    "profit",
    "profits",
    "expansion",
    "approval",
    "partnership",
    "order",
    "order win",
    "raises guidance",
    "raised guidance",
    "surge",
    "surges",
    "rally",
    "rallies",
    "buy",
    "outperform",
    "dividend",
    "bonus",
    "buyback",
)
NEGATIVE = (
    "fraud",
    "probe",
    "downgrade",
    "downgraded",
    "loss",
    "losses",
    "default",
    "penalty",
    "fine",
    "warning",
    "decline",
    "declines",
    "slump",
    "slumps",
    "investigation",
    "resign",
    "resigns",
    "sell",
    "underperform",
    "plunge",
    "falls",
)


WEIGHTS = {
    "technical": 0.35,
    "history": 0.25,
    "fundamentals": 0.25,
    "news": 0.15,
}


@dataclass
class Pillar:
    score: float | None
    note: str


@dataclass
class StockInput:
    name: UniverseName
    history: pd.DataFrame
    fundamentals: dict = field(default_factory=dict)
    headlines: list[str] = field(default_factory=list)


@dataclass
class ForwardCheck:
    sessions: int
    top_return: float | None
    rest_return: float | None
    benchmark_return: float | None
    leaders: list[tuple[str, float]] = field(default_factory=list)


@dataclass
class RankedStock:
    name: UniverseName
    score: float
    one_year_return: float | None
    adr_20d: float | None
    growth: float | None
    technical: Pillar
    history_view: Pillar
    fundamentals: Pillar
    news: Pillar
    already_subscribed: bool = False

    @property
    def why(self) -> str:
        notes = [
            part.note
            for part in (self.technical, self.history_view, self.fundamentals, self.news)
            if part.note
        ]
        if self.adr_20d is not None and self.adr_20d >= 0.020:
            notes.append(f"Wide 20d intraday swing ({self.adr_20d:.1%} ADR) suits VWAP ORB.")
        return " ".join(notes)


def _clip01(value: float) -> float:
    if math.isnan(value):
        return 0.5
    return max(0.0, min(1.0, value))


def _fraction(value, percent_above: float) -> float | None:
    if value is None:
        return None
    try:
        number = float(value)
    except (TypeError, ValueError):
        return None
    if math.isnan(number):
        return None
    if abs(number) > percent_above:
        number = number / 100.0
    return number


def _rsi(close: pd.Series, period: int = 14) -> pd.Series:
    delta = close.diff()
    gain = delta.clip(lower=0).rolling(period).mean()
    loss = (-delta.clip(upper=0)).rolling(period).mean()
    rs = gain / loss.replace(0, np.nan)
    return 100 - (100 / (1 + rs))


def compute_adr(history: pd.DataFrame, window: int = 20) -> float | None:
    """Compute trailing Average Daily Range ((high - low) / close) for intraday MIS selection."""
    if history is None or history.empty:
        return None
    if not {"high", "low", "close"}.issubset(history.columns):
        return None
    df = history[["high", "low", "close"]].astype(float).dropna()
    if df.empty:
        return None
    tail = df.tail(window)
    valid = tail[tail["close"] > 0]
    if valid.empty:
        return None
    adr_series = (valid["high"] - valid["low"]) / valid["close"]
    val = float(adr_series.mean())
    return None if math.isnan(val) else val


def technical_view(history: pd.DataFrame) -> tuple[Pillar, float | None]:
    """Score trend and momentum. Also return the trailing one-year price change."""
    if history is None or history.empty or "close" not in history.columns:
        return Pillar(None, "No price history."), None
    close = history["close"].astype(float).dropna()
    if len(close) < 200:
        return Pillar(None, "Fewer than 200 sessions, so the trend is not scored."), None
    volume = history["volume"].astype(float).reindex(close.index).fillna(0) if "volume" in history.columns else pd.Series(0, index=close.index)
    last = float(close.iloc[-1])
    sma50 = float(close.rolling(50).mean().iloc[-1])
    sma200 = float(close.rolling(200).mean().iloc[-1])
    rsi = float(_rsi(close).iloc[-1])
    ret_6m = last / float(close.iloc[-126]) - 1
    ret_1y = last / float(close.iloc[-min(252, len(close) - 1)]) - 1
    parts = [
        1.0 if last > sma200 else 0.0,
        1.0 if last > sma50 else 0.0,
        1.0 if sma50 > sma200 else 0.0,
        1.0 if 45 <= rsi <= 65 else 0.55 if 35 <= rsi <= 75 else 0.2,
        _clip01((ret_6m + 0.20) / 0.60),
    ]
    vol_short = float(volume.tail(20).mean())
    vol_long = float(volume.tail(60).mean())
    ret_20 = last / float(close.iloc[-21]) - 1
    if vol_long > 0 and ret_20 > 0 and vol_short > vol_long:
        parts.append(min(1.0, (vol_short / vol_long) / 1.5))
    elif vol_long > 0 and ret_20 < 0 and vol_short > vol_long * 1.2:
        parts.append(0.25)
    else:
        parts.append(0.5)
    if last > sma200 and sma50 > sma200:
        note = "Price is above a rising 200-day average."
    elif last < sma200:
        note = "Price is below the 200-day average."
    else:
        note = "The short average is still under the long average."
    return Pillar(sum(parts) / len(parts), note), ret_1y


def history_view(history: pd.DataFrame, one_year_return: float | None) -> Pillar:
    if one_year_return is None or history is None or history.empty:
        return Pillar(None, "")
    close = history["close"].astype(float).dropna()
    peak = close.cummax()
    drawdown = float(((close - peak) / peak.replace(0, np.nan)).min())
    drawdown_score = _clip01(1 + drawdown / 0.50)
    return_score = _clip01((one_year_return + 0.30) / 0.90)
    monthly = close.resample("ME").last().pct_change().dropna()
    positive_months = float((monthly > 0).mean()) if len(monthly) else 0.5
    score = (return_score + drawdown_score + positive_months) / 3
    if drawdown < -0.30:
        note = f"The worst peak-to-trough drop in this window was {drawdown:.0%}."
    else:
        note = f"Trailing price change is {one_year_return:.0%}."
    return Pillar(score, note)


def fundamental_view(raw: dict, sector: str) -> tuple[Pillar, float | None]:
    revenue = _fraction(raw.get("revenue_growth"), 1.5)
    earnings = _fraction(raw.get("earnings_growth"), 1.5)
    margin = _fraction(raw.get("profit_margin"), 1.5)
    roe = _fraction(raw.get("return_on_equity"), 2.0)
    debt = _fraction(raw.get("debt_to_equity"), 5.0)
    growth_bits = [value for value in (revenue, earnings) if value is not None]
    growth = sum(growth_bits) / len(growth_bits) if growth_bits else None
    parts: list[float] = []
    if revenue is not None:
        parts.append(_clip01((revenue + 0.05) / 0.30))
    if earnings is not None:
        parts.append(_clip01((earnings + 0.05) / 0.30))
    if margin is not None:
        parts.append(_clip01(margin / 0.25))
    if roe is not None:
        parts.append(_clip01(roe / 0.25))
    if sector != "financial" and debt is not None:
        parts.append(_clip01(1 - debt / 2))
    if not parts:
        return Pillar(None, "Published fundamentals were missing."), growth
    note = "Published growth, margin, and returns are mixed."
    if growth is not None and growth >= 0.12 and (margin is None or margin >= 0.10):
        note = "Published revenue or earnings growth is above 12%."
    elif growth is not None and growth < 0:
        note = "Published revenue or earnings growth is negative."
    return Pillar(sum(parts) / len(parts), note), growth


def news_view(headlines: list[str]) -> Pillar:
    if not headlines:
        return Pillar(None, "No recent headlines.")
    scored = 0
    total = 0.0
    for title in headlines[:12]:
        text = title.lower()
        pos = sum(1 for word in POSITIVE if word in text)
        neg = sum(1 for word in NEGATIVE if word in text)
        if pos or neg:
            scored += 1
            total += pos - neg
    if scored == 0:
        return Pillar(0.5, "Headlines had no clear positive or negative tone.")
    average = total / scored
    tone = "Recent headlines lean positive." if average > 0.3 else "Recent headlines lean negative." if average < -0.3 else "Recent headlines are mixed."
    return Pillar(_clip01(0.5 + average / 4), tone)


def rank_stocks(stocks: list[StockInput], subscribed: set[str] | None = None) -> list[RankedStock]:
    """Rank stocks by a weighted score. Missing pillars are left out of the weight."""
    subscribed = subscribed or set()
    ranked: list[RankedStock] = []
    for stock in stocks:
        technical, one_year = technical_view(stock.history)
        adr_20d = compute_adr(stock.history, window=20)
        history = history_view(stock.history, one_year)
        fundamentals, growth = fundamental_view(stock.fundamentals, stock.name.sector)
        news = news_view(stock.headlines)
        pillars = {
            "technical": technical.score,
            "history": history.score,
            "fundamentals": fundamentals.score,
            "news": news.score,
        }
        if technical.score is None:
            continue
        available = {key: value for key, value in pillars.items() if value is not None}
        weight_sum = sum(WEIGHTS[key] for key in available)
        score = 100 * sum(available[key] * WEIGHTS[key] for key in available) / weight_sum
        ranked.append(
            RankedStock(
                name=stock.name,
                score=score,
                one_year_return=one_year,
                adr_20d=adr_20d,
                growth=growth,
                technical=technical,
                history_view=history,
                fundamentals=fundamentals,
                news=news,
                already_subscribed=stock.name.instrument_key in subscribed,
            )
        )
    ranked.sort(key=lambda item: item.score, reverse=True)
    return ranked
def forward_check(
    stocks: list[StockInput],
    holdout_sessions: int = 126,
    top_n: int = 5,
    benchmark: pd.DataFrame | None = None,
) -> ForwardCheck:
    """Rank on prices before the holdout, then measure the return after that date.

    Headlines and fundamentals are left out. The feeds only have today's values,
    so they were not known on the earlier date.
    """
    past_inputs: list[StockInput] = []
    later: dict[str, tuple[str, float]] = {}
    for stock in stocks:
        history = stock.history
        if history is None or history.empty or "close" not in history.columns:
            continue
        history = history.dropna(subset=["close"])
        if len(history) < 200 + holdout_sessions + 1:
            continue
        start = float(history["close"].iloc[-holdout_sessions - 1])
        end = float(history["close"].iloc[-1])
        if start <= 0:
            continue
        later[stock.name.symbol] = (stock.name.name, end / start - 1)
        past_inputs.append(StockInput(name=stock.name, history=history.iloc[:-holdout_sessions].copy()))
    ranked = rank_stocks(past_inputs)
    ordered = [later[item.name.symbol] for item in ranked if item.name.symbol in later]
    if len(ordered) <= top_n:
        return ForwardCheck(holdout_sessions, None, None, _window_return(benchmark, holdout_sessions), [])
    leaders = ordered[:top_n]
    rest = ordered[top_n:]
    return ForwardCheck(
        sessions=holdout_sessions,
        top_return=sum(value for _, value in leaders) / len(leaders),
        rest_return=sum(value for _, value in rest) / len(rest),
        benchmark_return=_window_return(benchmark, holdout_sessions),
        leaders=leaders,
    )


def _window_return(history: pd.DataFrame | None, holdout_sessions: int) -> float | None:
    if history is None or history.empty or "close" not in history.columns:
        return None
    close = history["close"].dropna()
    if len(close) <= holdout_sessions:
        return None
    start = float(close.iloc[-holdout_sessions - 1])
    end = float(close.iloc[-1])
    if start <= 0:
        return None
    return end / start - 1


def _pct(value: float | None) -> str:
    if value is None or (isinstance(value, float) and math.isnan(value)):
        return "n/a"
    return f"{value:.0%}"


def _pct_1d(value: float | None) -> str:
    if value is None or (isinstance(value, float) and math.isnan(value)):
        return "n/a"
    return f"{value:.1%}"


def _num(value: float | None) -> str:
    if value is None:
        return "n/a"
    return f"{value:.0f}"


def _forward_paragraph(forward: ForwardCheck | None) -> str:
    if forward is None or forward.top_return is None or not forward.leaders:
        return "There was not enough earlier price history to check what a past ranking earned afterward."
    leaders = ", ".join(html.escape(name) for name, _ in forward.leaders)
    text = (
        f"About six months ago, a ranking that used only prices known then put {leaders} at the top. "
        f"Over the next {forward.sessions} trading sessions those names returned {_pct(forward.top_return)} on average, "
        f"and the other names in the list returned {_pct(forward.rest_return)}."
    )
    if forward.benchmark_return is not None:
        text += f" The Nifty returned {_pct(forward.benchmark_return)} in that same window."
    if forward.rest_return is not None and forward.top_return < forward.rest_return:
        text += " In this window the higher scores did not go on to earn more than the rest of the list."
    elif forward.benchmark_return is not None and forward.top_return < forward.benchmark_return:
        text += " In this window the higher scores did not go on to earn more than the Nifty."
    else:
        text += " In this window the higher scores went on to earn more than the rest of the list."
    text += " One six-month window is not enough to treat the next score as the best future return."
    return text


def render_html(
    ranked: list[RankedStock],
    as_of: str,
    top: int = 8,
    forward: ForwardCheck | None = None,
) -> str:
    """One-page report. The first row is the highest score, not a promised return."""
    shown = ranked[:top]
    fresh = [item for item in shown if not item.already_subscribed]
    rows = []
    for index, item in enumerate(shown, start=1):
        tag = "already in the engine" if item.already_subscribed else "not in the engine yet"
        rows.append(
            "<tr>"
            f"<td>{index}</td>"
            f"<td>{html.escape(item.name.name)}<br><span class=\"meta\">{html.escape(item.name.symbol)} · {html.escape(tag)}</span></td>"
            f"<td>{_num(item.score)}</td>"
            f"<td>{_pct_1d(item.adr_20d)}</td>"
            f"<td>{_pct(item.one_year_return)}</td>"
            f"<td>{_pct(item.growth)}</td>"
            f"<td>{html.escape(item.why)}</td>"
            "</tr>"
        )
    if fresh:
        fresh_line = ", ".join(html.escape(item.name.name) for item in fresh)
        fresh_paragraph = f"Among the top {len(shown)}, these are not in the engine subscription list: {fresh_line}."
    else:
        fresh_paragraph = "Every name in this short list is already subscribed by the engine."
    lead = shown[0].name.name if shown else "none"
    body_rows = "\n".join(rows) if rows else "<tr><td colspan=\"7\">No stock had enough history to score.</td></tr>"
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>NEXUS stock screen {html.escape(as_of)}</title>
  <style>
    body {{ font-family: Georgia, serif; max-width: 56rem; margin: 2.5rem auto; padding: 0 1.25rem; color: #1c1917; background: #fafaf9; }}
    h1 {{ font-size: 1.6rem; margin-bottom: 0.25rem; }}
    p, td {{ line-height: 1.45; }}
    table {{ width: 100%; border-collapse: collapse; margin-top: 1rem; }}
    th, td {{ text-align: left; vertical-align: top; padding: 0.55rem 0.4rem; border-bottom: 1px solid #e7e5e4; }}
    th {{ font-size: 0.85rem; }}
    .meta {{ color: #57534e; font-size: 0.9rem; }}
  </style>
</head>
<body>
  <h1>NEXUS stock screen {html.escape(as_of)}</h1>
  <p>This ranks {len(ranked)} liquid NSE names using the price trend, the path of that price, published growth and profitability, and the tone of recent headlines. The highest score today is {html.escape(lead)}. That is the strongest mix inside this list. It is not a forecast that this name will earn the highest future return.</p>
  <p class="meta">Intraday ADR (20d) measures the average daily (high - low) / close swing over the past 20 sessions—higher values (above 2.0%) offer wider intraday range for VWAP ORB trades. Past price change is shown beside the score so the two are not confused. This screen does not place orders.</p>
  <p>{fresh_paragraph}</p>
  <h2>What a past ranking earned afterward</h2>
  <p>{_forward_paragraph(forward)}</p>
  <table>
    <thead>
      <tr>
        <th>Rank</th>
        <th>Name</th>
        <th>Score</th>
        <th>Intraday ADR (20d)</th>
        <th>1-year price</th>
        <th>Published growth</th>
        <th>Why</th>
      </tr>
    </thead>
    <tbody>
      {body_rows}
    </tbody>
  </table>
</body>
</html>
"""

def _google_news_rss_titles(company_name: str, limit: int = 10) -> list[str]:
    """Fetch recent India-focused headlines from Google News RSS without extra dependencies."""
    import urllib.parse
    import urllib.request
    import xml.etree.ElementTree as ET

    query = urllib.parse.quote(f"{company_name} NSE stock")
    url = f"https://google.com{query}&hl=en-IN&gl=IN&ceid=IN:en"
    req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
    titles: list[str] = []
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            xml_bytes = resp.read()
        root = ET.fromstring(xml_bytes)
        for item in root.findall(".//item"):
            title_el = item.find("title")
            if title_el is not None and title_el.text:
                # Strip trailing " - Publisher Name" so publisher words don't skew sentiment
                clean = title_el.text.rsplit(" - ", 1)[0].strip()
                if clean:
                    titles.append(clean)
            if len(titles) >= limit:
                break
    except Exception:
        return []
    return titles


def _headline_titles(payload) -> list[str]:
    titles: list[str] = []
    if not payload:
        return titles
    for item in payload:
        if not isinstance(item, dict):
            continue
        title = item.get("title")
        content = item.get("content")
        if not title and isinstance(content, dict):
            title = content.get("title")
        if title:
            titles.append(str(title))
    return titles


def _flatten_info(info: dict) -> dict:
    return {
        "revenue_growth": info.get("revenueGrowth"),
        "earnings_growth": info.get("earningsGrowth") or info.get("earningsQuarterlyGrowth"),
        "profit_margin": info.get("profitMargins"),
        "return_on_equity": info.get("returnOnEquity"),
        "debt_to_equity": info.get("debtToEquity"),
    }


def _close_frame(frame: pd.DataFrame) -> pd.DataFrame:
    if frame is None or frame.empty:
        return pd.DataFrame(columns=["high", "low", "close", "volume"])
    if isinstance(frame.columns, pd.MultiIndex):
        for level in range(frame.columns.nlevels):
            labels = [str(value).lower() for value in frame.columns.get_level_values(level)]
            if "close" in labels or "adj close" in labels:
                frame = frame.copy()
                frame.columns = labels
                break
    renamed = frame.rename(columns={column: str(column).lower() for column in frame.columns})
    close_col = "close" if "close" in renamed.columns else "adj close" if "adj close" in renamed.columns else None
    if close_col is None:
        return pd.DataFrame(columns=["high", "low", "close", "volume"])
    out = pd.DataFrame({"close": renamed[close_col]})
    out["high"] = renamed["high"] if "high" in renamed.columns else out["close"]
    out["low"] = renamed["low"] if "low" in renamed.columns else out["close"]
    out["volume"] = renamed["volume"] if "volume" in renamed.columns else 0.0
    return out.dropna(subset=["close"])


def fetch_inputs(universe: tuple[UniverseName, ...] | list[UniverseName]) -> list[StockInput]:
    """Download two years of daily prices, quote fundamentals, and India + Yahoo headlines."""
    import yfinance as yf

    symbols = [item.symbol for item in universe]
    downloaded = yf.download(
        symbols,
        period="2y",
        interval="1d",
        auto_adjust=True,
        progress=False,
        group_by="ticker",
        threads=True,
    )
    inputs: list[StockInput] = []
    for item in universe:
        if len(symbols) == 1:
            history = _close_frame(downloaded)
        else:
            try:
                history = _close_frame(downloaded[item.symbol])
            except (KeyError, TypeError):
                history = pd.DataFrame(columns=["high", "low", "close", "volume"])
        fundamentals: dict = {}
        headlines: list[str] = []
        try:
            ticker = yf.Ticker(item.symbol)
            fundamentals = _flatten_info(ticker.info or {})
            headlines = _headline_titles(getattr(ticker, "news", None))
        except Exception:
            fundamentals = {}
            headlines = []

        # Merge India-specific Google News RSS headlines (deduplicated)
        rss_titles = _google_news_rss_titles(item.name, limit=10)
        seen = {h.lower() for h in headlines}
        for title in rss_titles:
            if title.lower() not in seen:
                headlines.append(title)
                seen.add(title.lower())

        inputs.append(StockInput(name=item, history=history, fundamentals=fundamentals, headlines=headlines))
    return inputs


def fetch_benchmark(symbol: str = "^NSEI") -> pd.DataFrame:
    """Daily Nifty closes for the same two-year window as the stock screen."""
    import yfinance as yf

    downloaded = yf.download(
        symbol,
        period="2y",
        interval="1d",
        auto_adjust=True,
        progress=False,
        threads=False,
    )
    return _close_frame(downloaded)
