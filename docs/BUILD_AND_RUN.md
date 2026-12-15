# Build and run NEXUS

NEXUS is built and started from Ubuntu on WSL. The project on this machine lives at `D:\NEXUS`, which WSL sees as `/mnt/d/NEXUS`.

There are three run modes:

| Mode | Market data | Orders |
|------|-------------|--------|
| `simulation` | Built-in mock feed | Instant paper fills |
| `paper` | Live Upstox feed | Instant paper fills |
| `live` | Live Upstox feed | Real Upstox orders |

Use `paper` until a strategy has been checked on recorded data. `live` sends real cash MIS orders.

## One-time setup

Open Ubuntu (WSL) and install the build tools once:

```bash
bash /mnt/d/NEXUS/scripts/setup_wsl.sh
```

That installs CMake, Ninja, a C++ compiler, Protobuf, OpenSSL, Boost, and the Python research packages.

## Build

From WSL:

```bash
cd /mnt/d/NEXUS
cmake --preset debug
cmake --build --preset debug
```

The program is `build/debug/nexus_engine`. This preset includes address and undefined-behavior checks, so it is the right build while you are still testing.

A faster optimized build, without those checks:

```bash
cmake --preset release
cmake --build --preset release
```

That binary is `build/release/nexus_engine`. The commands below use the debug binary. Swap the path if you built release.

Run the tests from the repository root:

```bash
ctest --preset debug --output-on-failure
```

Use `ctest --preset release` after a release build. Each test is its own binary: `test_spsc_queue`, `test_order_book`, `test_risk_manager`, `test_indicators`, `test_protobuf_decoder`, `test_parquet_writer`, `test_config`, `test_upstox_oms`, and `test_vwap_strategy`.

## Start in simulation

No Upstox token is required. The feed is fake prices.

```bash
cd /mnt/d/NEXUS
./build/debug/nexus_engine --config configs/nexus_config.json --env simulation
```

Stop it with Ctrl+C. Logs are written to `logs/nexus.log`. Ticks and bars are written under `data/`.

On startup you should see the engine name, `simulation` mode, the strategy (`vwap_session` by default), and a mock feed. The VWAP strategy only enters between 09:30 and 15:10 IST, so a run outside that window records data and does not send orders.

## Start in paper mode

Paper mode uses the real Upstox feed and simulated fills. It needs a fresh access token. Upstox tokens expire at 3:30 AM every day, so renew one each morning before the open.

### Renew the token

On Windows, in PowerShell, from `D:\NEXUS`:

```powershell
python scripts\renew_upstox_token.py
```

Copy `configs/nexus_config.example.json` to `configs/nexus_config.json` if you do not already have one. Put `upstox.api_key` and `upstox.api_secret` in that local file. The real config is gitignored. The script opens the Upstox login page and waits on `http://127.0.0.1:5000/callback`. Approve the login in the browser. It writes the token to `.upstox_token` and does not print the secret.

Leave `upstox.auth_token` empty in the config file. Do not commit the API secret. `.upstox_token` is gitignored.

### Run

Start this before 09:15 IST, on the network the laptop will keep, and leave the machine awake until 15:10. The token from the previous day is already dead after 3:30 AM.

```bash
cd /mnt/d/NEXUS
bash scripts/run_paper_session.sh
```

A good start looks like this in `logs/nexus.log`:

- `starting in [paper] mode`
- `UpstoxWebSocketClient authorized`
- `Sent Upstox subscription` with your instrument keys
- `First price inst=` once each subscribed name starts ticking

PnL is printed about every 5 seconds. Outside 09:30–15:10 IST, or while price is still inside the opening range, there is no order. Index keys are watched and are not ordered. `scripts/run_paper.sh` stops after 25 seconds; do not use it for the session.

## What to edit before a real session

All of this is in `configs/nexus_config.json`.

- `market_data.subscriptions`: Upstox instrument keys. `NSE_EQ|INE002A01018` is Reliance. One key means one stock. Index keys such as `NSE_INDEX|Nifty 50` can be watched, but this engine sends cash MIS orders and cannot trade an index.
- `strategy.name`: `vwap_session` or `ema_cross`.
- `strategy.order_quantity`: shares per signal. Default is 10.
- `strategy.session_open`, `strategy.flatten_time`: IST times. Defaults are 09:15 and 15:10.
- `market_data.synthetic_bar_interval_seconds`: bar size. Default is 60.
- `risk.max_daily_loss_inr`: daily loss that trips the kill switch. Default is 50000.

`--env` on the command line overrides `system.environment` in the file.

## Day report

After you stop the engine, from Windows:

```powershell
python scripts\day_report.py --date 2026-12-14
```

That writes `reports\2026-12-14.html`. Open it in a browser. It lists every subscribed symbol, the last P&L line from `logs\nexus.log`, and an after-cost VWAP result for each bar file under `data\`. Omit `--date` to use today's IST date.

## Stock screen

This is a separate research report. It does not start the engine and it does not place orders. From Windows, with the Python packages in `python/requirements.txt` installed:

```powershell
python scripts\screen_stocks.py
```

That downloads about two years of daily prices, published fundamentals, and recent headlines for the liquid NSE list in `python/nexus_research/universe.py`, then writes `reports\screen-YYYY-MM-DD.html`. The top row is the highest research score in that list. The score mixes trend, the path of the price, published growth and profitability, and headline tone. The report also checks what a price-only ranking from about six months earlier earned afterward, against the rest of the list and the Nifty. It is not a promise of the best future return.

## Stop

Press Ctrl+C in the terminal that is running the engine.

If the process stays up after Ctrl+C, the websocket close is stuck. From another WSL terminal:

```bash
pkill -f nexus_engine
```

## Useful flags

```text
./build/debug/nexus_engine --help
./build/debug/nexus_engine --config configs/nexus_config.json --env paper
./build/debug/nexus_engine --config configs/nexus_config.json --env simulation
```
