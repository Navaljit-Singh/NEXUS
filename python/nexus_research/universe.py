"""Liquid NSE names the research screen can rank.

Instrument keys are included only where the ISIN is the one already used by the
engine or is the standard NSE equity ISIN for that company. The screen itself
uses the Yahoo symbol.
"""

from dataclasses import dataclass


@dataclass(frozen=True)
class UniverseName:
    symbol: str
    name: str
    sector: str
    instrument_key: str = ""


UNIVERSE: tuple[UniverseName, ...] = (
    UniverseName("RELIANCE.NS", "Reliance", "energy", "NSE_EQ|INE002A01018"),
    UniverseName("TCS.NS", "TCS", "technology", "NSE_EQ|INE467B01029"),
    UniverseName("INFY.NS", "Infosys", "technology", "NSE_EQ|INE009A01021"),
    UniverseName("HDFCBANK.NS", "HDFC Bank", "financial", "NSE_EQ|INE040A01034"),
    UniverseName("ICICIBANK.NS", "ICICI Bank", "financial", "NSE_EQ|INE090A01021"),
    UniverseName("SBIN.NS", "State Bank of India", "financial", "NSE_EQ|INE062A01020"),
    UniverseName("BHARTIARTL.NS", "Bharti Airtel", "communication", "NSE_EQ|INE397D01024"),
    UniverseName("ITC.NS", "ITC", "consumer", "NSE_EQ|INE154A01025"),
    UniverseName("LT.NS", "Larsen & Toubro", "industrial", "NSE_EQ|INE018A01030"),
    UniverseName("HINDUNILVR.NS", "Hindustan Unilever", "consumer", "NSE_EQ|INE030A01027"),
    UniverseName("AXISBANK.NS", "Axis Bank", "financial", "NSE_EQ|INE238A01034"),
    UniverseName("KOTAKBANK.NS", "Kotak Mahindra Bank", "financial", "NSE_EQ|INE237A01028"),
    UniverseName("BAJFINANCE.NS", "Bajaj Finance", "financial", "NSE_EQ|INE296A01024"),
    UniverseName("MARUTI.NS", "Maruti Suzuki", "auto", "NSE_EQ|INE585B01010"),
    UniverseName("SUNPHARMA.NS", "Sun Pharma", "healthcare", "NSE_EQ|INE044A01036"),
    UniverseName("TITAN.NS", "Titan", "consumer", "NSE_EQ|INE280A01028"),
    UniverseName("TRENT.NS", "Trent", "consumer", "NSE_EQ|INE849A01020"),
    UniverseName("ASIANPAINT.NS", "Asian Paints", "consumer", "NSE_EQ|INE021A01026"),
    UniverseName("WIPRO.NS", "Wipro", "technology", "NSE_EQ|INE075A01022"),
    UniverseName("HCLTECH.NS", "HCL Technologies", "technology", "NSE_EQ|INE860A01027"),
    UniverseName("ULTRACEMCO.NS", "UltraTech Cement", "industrial", "NSE_EQ|INE481G01011"),
    UniverseName("NTPC.NS", "NTPC", "utilities", "NSE_EQ|INE733E01010"),
    UniverseName("POWERGRID.NS", "Power Grid", "utilities", "NSE_EQ|INE752E01010"),
    UniverseName("M&M.NS", "Mahindra & Mahindra", "auto", "NSE_EQ|INE101A01026"),
    UniverseName("NESTLEIND.NS", "Nestle India", "consumer", "NSE_EQ|INE239A01024"),
)
