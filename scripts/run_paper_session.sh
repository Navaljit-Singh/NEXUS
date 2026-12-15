#!/usr/bin/env bash
# Foreground paper session. Renew the token after 3:30 IST before using this.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ ! -s .upstox_token ]]; then
  echo "No .upstox_token. On Windows run: python scripts/renew_upstox_token.py"
  exit 1
fi
if [[ ! -x build/debug/nexus_engine ]]; then
  echo "Missing build/debug/nexus_engine. From this directory: cmake --preset debug && cmake --build --preset debug"
  exit 1
fi
export UPSTOX_ACCESS_TOKEN
UPSTOX_ACCESS_TOKEN="$(cat .upstox_token)"
exec ./build/debug/nexus_engine --config configs/nexus_config.json --env paper
