#!/usr/bin/env bash
# Verify the local coturn instance answers STUN binding requests.
# Requires: brew install coturn, and run-local.sh already running.
set -euo pipefail
"$(brew --prefix coturn)/bin/turnutils_stunclient" 127.0.0.1
