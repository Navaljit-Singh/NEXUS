"""Equity-intraday cost model for NEXUS research.

Figures are a planning model for NSE cash MIS trades, not a broker contract.
Brokerage matches the common retail cap of 0.1% or ₹20 per order. STT, stamp,
exchange, SEBI and GST rates change; edit the defaults when the circulars change.
"""

from dataclasses import dataclass


@dataclass
class EquityIntradayCosts:
    """Per-order costs for NSE equity intraday (MIS) trades."""

    brokerage_rate: float = 0.001
    brokerage_cap_inr: float = 20.0
    stt_sell_rate: float = 0.00025
    exchange_rate: float = 0.0000297
    sebi_rate: float = 0.000001
    stamp_buy_rate: float = 0.00003
    gst_rate: float = 0.18
    slippage_bps: float = 1.0

    def execution_price(self, price: float, side: str) -> float:
        slip = price * (self.slippage_bps / 10_000.0)
        if side == "BUY":
            return price + slip
        return price - slip

    def order_charges(self, side: str, price: float, quantity: int) -> float:
        turnover = price * quantity
        brokerage = min(self.brokerage_cap_inr, turnover * self.brokerage_rate)
        stt = turnover * self.stt_sell_rate if side == "SELL" else 0.0
        exchange = turnover * self.exchange_rate
        sebi = turnover * self.sebi_rate
        stamp = turnover * self.stamp_buy_rate if side == "BUY" else 0.0
        gst = self.gst_rate * (brokerage + exchange + sebi)
        return brokerage + stt + exchange + sebi + stamp + gst
