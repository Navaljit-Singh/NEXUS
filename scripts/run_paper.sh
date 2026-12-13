#!/usr/bin/env bash
# Short paper smoke run (25 seconds). For a real session, follow docs/BUILD_AND_RUN.md.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ ! -s .upstox_token ]]; then
  echo "TOKEN_MISSING"
  exit 1
fi
export UPSTOX_ACCESS_TOKEN
UPSTOX_ACCESS_TOKEN="$(cat .upstox_token)"
exec timeout --signal=INT 25 ./build/debug/nexus_engine --config configs/nexus_config.json --env paper
