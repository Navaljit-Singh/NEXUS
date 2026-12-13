# NEXUS

C++20 trading engine for NSE cash through Upstox, plus a Python research layer. The engine is built on Ubuntu, including WSL. Reports and the stock screen run from Windows or from that same Python environment.

## What it does

The engine reads `configs/nexus_config.json`, subscribes to Upstox instrument keys, builds bars, and runs one strategy. The default strategy is `vwap_session`: it records the 09:15–09:30 IST opening range, then trades a break from session VWAP until 15:10 IST. `ema_cross` is the other built-in strategy.

| Mode | Market data | Orders |
|------|-------------|--------|
| `simulation` | Built-in mock feed | Fills inside the process |
| `paper` | Live Upstox feed | Fills inside the process |
| `live` | Live Upstox feed | Real Upstox cash MIS orders |

`paper` is the mode to use until a strategy has been checked on recorded data. `live` sends real orders.

Python code under `python/nexus_research` loads the Parquet bars the engine writes, replays the VWAP rules with equity intraday costs, and can rank a fixed list of liquid NSE names. That ranking is a research report. It does not place orders, and a high score is not a promise of the best future return.

Full command sequences are in [docs/BUILD_AND_RUN.md](docs/BUILD_AND_RUN.md).

## Layout

```
NEXUS/
├── apps/nexus_engine/main.cpp     # Process entry
├── CMakeLists.txt
├── CMakePresets.json              # debug and release
├── configs/nexus_config.example.json
├── docs/BUILD_AND_RUN.md
├── include/nexus/                 # core, market data, book, strategy, OMS, risk
├── src/
├── proto/MarketDataFeed.proto
├── tests/                         # One CTest binary per file
├── python/nexus_research/         # Bars, backtest, costs, metrics, stock screen
├── python/tests/
├── scripts/                       # WSL setup, token renew, day report, stock screen
├── reports/                       # HTML day reports and stock screens
├── data/                          # Parquet output, gitignored
└── logs/                          # gitignored
```

`configs/nexus_config.json` is gitignored. Copy the example file and put the Upstox API key and secret only in the local copy.

## Build

From WSL, after `bash scripts/setup_wsl.sh`:

```bash
cd /mnt/d/NEXUS
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

`debug` is the build to use while testing. It compiles with address and undefined-behavior sanitizers. The binary is `build/debug/nexus_engine`.

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
```

`release` is the optimized build. The binary is `build/release/nexus_engine`. There is no separate sanitizer preset.

CTest targets: `test_spsc_queue`, `test_order_book`, `test_risk_manager`, `test_indicators`, `test_protobuf_decoder`, `test_parquet_writer`, `test_config`, `test_upstox_oms`, `test_vwap_strategy`.

## Run

```bash
cd /mnt/d/NEXUS
./build/debug/nexus_engine --config configs/nexus_config.json --env simulation
```

```bash
export UPSTOX_ACCESS_TOKEN=$(cat .upstox_token)
./build/debug/nexus_engine --config configs/nexus_config.json --env paper
```

`--env` accepts `simulation` (or anything other than `paper` and `live`), `paper`, and `live`. `--help` prints the flags. Renew the Upstox token from Windows with `python scripts/renew_upstox_token.py` before the cash session. Tokens expire at 3:30 AM.

## Configuration

These are the keys the loader reads.

| Key | Role |
|-----|------|
| `system.environment` | `simulation`, `paper`, or `live` |
| `upstox.api_key`, `upstox.api_secret` | OAuth client. Local file only |
| `upstox.auth_token` | Leave empty. The process reads `UPSTOX_ACCESS_TOKEN` |
| `upstox.order_poll_interval_ms` | How often live orders are polled |
| `market_data.subscriptions` | Upstox instrument keys, in id order |
| `market_data.synthetic_bar_interval_seconds` | Bar size in seconds |
| `strategy.name` | `vwap_session` or `ema_cross` |
| `strategy.order_quantity` | Shares per signal |
| `strategy.session_open`, `strategy.flatten_time` | IST session bounds |
| `risk.max_daily_loss_inr` | Daily loss that trips the kill switch |
| `storage.parquet_directory` | Where bars are written |
| `logging.level`, `logging.log_file` | Log level and path |

## Python research

From the repository root, with the packages in `python/requirements.txt` installed:

```powershell
python python\tests\test_vwap_backtest.py
python python\tests\test_screener.py
python scripts\day_report.py
python scripts\screen_stocks.py
```

| Module | Role |
|--------|------|
| `data_loader.py` | Read Parquet bars written by the engine |
| `backtest.py` | EMA crossover and session-VWAP replay |
| `costs.py` | NSE cash intraday charges |
| `metrics.py` | Sharpe, Sortino, Calmar, max drawdown |
| `screener.py` | Rank the universe from trend, history, published fundamentals, and headline tone |
| `universe.py` | The liquid NSE list that screen uses |

`scripts/day_report.py` writes `reports/YYYY-MM-DD.html` for one engine session. `scripts/screen_stocks.py` writes `reports/screen-YYYY-MM-DD.html`. The screen's top row is the highest score that day. The same report checks what a price-only ranking from about six months earlier returned afterward, next to the rest of the list and the Nifty. That check can show the higher scores earned less. It is one window, not a forecast.

## License

MIT. Copyright 2024 NEXUS contributors.
