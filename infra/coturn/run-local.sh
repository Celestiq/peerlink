#!/usr/bin/env bash
# Run coturn locally (STUN + TURN on 127.0.0.1:3478) using turnserver.conf.
# Requires: brew install coturn
set -euo pipefail
cd "$(dirname "$0")"
exec "$(brew --prefix coturn)/bin/turnserver" -c turnserver.conf
