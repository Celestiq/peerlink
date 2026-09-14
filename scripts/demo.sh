#!/usr/bin/env bash
# PeerLink live demo — single entrypoint.
#
# Boots a real local coturn (STUN/TURN) and a real Rendezvous Server, then
# runs two peerlink_sim instances (real production peerlink_* C sources,
# linked against the host_shim in place of ESP-IDF) that register, discover
# each other, exchange ICE candidates + credentials, establish a direct P2P
# connection, and pass a message end to end.
#
# Usage: scripts/demo.sh
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEMO_DIR="$ROOT/.demo_run"
RS_PORT=9000
STUN_PORT=3478
MESSAGE="hello from device-a (peerlink demo)"
DURATION=45

RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[0;33m'
CYAN='\033[0;36m'; MAGENTA='\033[0;35m'; BOLD='\033[1m'; RESET='\033[0m'

PIDS=()
cleanup() {
  echo -e "\n${BOLD}shutting down demo processes...${RESET}"
  for pid in "${PIDS[@]:-}"; do
    kill "$pid" >/dev/null 2>&1 || true
  done
  wait 2>/dev/null || true
}
trap cleanup EXIT INT TERM

fail() { echo -e "${RED}${BOLD}error:${RESET} $1" >&2; exit 1; }

port_in_use() { lsof -i ":$1" >/dev/null 2>&1; }

prefix() {
  # $1 label  $2 ansi color
  awk -v l="$1" -v c="$2" -v r="$RESET" '{ printf "%s[%-9s]%s %s\n", c, l, r, $0; fflush() }'
}

start_bg() {
  # $1 logfile  $2.. command
  local logfile="$1"; shift
  "$@" >"$logfile" 2>&1 &
  PIDS+=($!)
}

tail_prefixed() {
  # $1 logfile  $2 label  $3 color
  ( tail -n +1 -f "$1" | prefix "$2" "$3" ) &
  PIDS+=($!)
}

wait_for_port() {
  # $1 port  $2 what  $3 timeout-seconds
  local port="$1" what="$2" timeout="${3:-10}" waited=0
  while ! port_in_use "$port"; do
    sleep 0.5; waited=$((waited + 1))
    if [ "$waited" -ge $((timeout * 2)) ]; then fail "$what did not come up on port $port within ${timeout}s (see $DEMO_DIR/logs/)"; fi
  done
}

echo -e "${BOLD}== PeerLink live demo ==${RESET}"

# --- preflight ---
command -v cmake >/dev/null || fail "cmake not found"
command -v go >/dev/null || fail "go not found"
TURNSERVER="$(command -v turnserver || echo "$(brew --prefix coturn 2>/dev/null)/bin/turnserver")"
[ -x "$TURNSERVER" ] || fail "coturn's turnserver not found (brew install coturn)"

port_in_use "$RS_PORT" && fail "port $RS_PORT already in use — stop whatever's using it (old rendezvous server?) and re-run. A stale RS binary has caused real protocol-mismatch bugs here before (see docs/BUILD_LOGS.md, 2026-08-16), so this one always starts fresh rather than reusing what's there."

rm -rf "$DEMO_DIR"
mkdir -p "$DEMO_DIR/logs"

# --- build (uses cached artifacts if unchanged) ---
echo -e "${BOLD}[build]${RESET} sim harness..."
cmake -S "$ROOT/sim" -B "$ROOT/sim/build" >"$DEMO_DIR/logs/cmake-configure.log" 2>&1 \
  || fail "cmake configure failed, see $DEMO_DIR/logs/cmake-configure.log"
cmake --build "$ROOT/sim/build" >"$DEMO_DIR/logs/cmake-build.log" 2>&1 \
  || fail "cmake build failed, see $DEMO_DIR/logs/cmake-build.log"

echo -e "${BOLD}[build]${RESET} rendezvous server..."
( cd "$ROOT/rendezvous" && go build -o "$DEMO_DIR/rendezvous" ./cmd/rendezvous ) \
  >"$DEMO_DIR/logs/go-build.log" 2>&1 \
  || fail "go build failed, see $DEMO_DIR/logs/go-build.log"

if port_in_use "$STUN_PORT"; then
  echo -e "${BOLD}[1/4]${RESET} coturn already running on :$STUN_PORT — reusing it (stateless infra, safe to share)."
else
  echo -e "${BOLD}[1/4]${RESET} starting coturn (STUN/TURN on :$STUN_PORT)..."
  start_bg "$DEMO_DIR/logs/coturn.log" "$TURNSERVER" -c "$ROOT/infra/coturn/turnserver.conf"
  tail_prefixed "$DEMO_DIR/logs/coturn.log" "coturn" "$CYAN"
  wait_for_port "$STUN_PORT" "coturn" 10
fi

echo -e "${BOLD}[2/4]${RESET} starting rendezvous server (:$RS_PORT)..."
start_bg "$DEMO_DIR/logs/rs.log" "$DEMO_DIR/rendezvous" -addr ":$RS_PORT"
tail_prefixed "$DEMO_DIR/logs/rs.log" "rs" "$YELLOW"
wait_for_port "$RS_PORT" "rendezvous server" 10

echo -e "${BOLD}[3/4]${RESET} starting device-b (listener)..."
start_bg "$DEMO_DIR/logs/device-b.log" "$ROOT/sim/build/peerlink_sim" \
  --name device-b --rs-port "$RS_PORT" --stun-port "$STUN_PORT" \
  --data-dir "$DEMO_DIR/data/device-b" --duration "$DURATION" --verbose
tail_prefixed "$DEMO_DIR/logs/device-b.log" "device-b" "$MAGENTA"

sleep 1.5

echo -e "${BOLD}[4/4]${RESET} starting device-a (initiator, connects to device-b)..."
start_bg "$DEMO_DIR/logs/device-a.log" "$ROOT/sim/build/peerlink_sim" \
  --name device-a --connect device-b --send "$MESSAGE" \
  --rs-port "$RS_PORT" --stun-port "$STUN_PORT" \
  --data-dir "$DEMO_DIR/data/device-a" --duration "$DURATION" --verbose
tail_prefixed "$DEMO_DIR/logs/device-a.log" "device-a" "$GREEN"

echo -e "${BOLD}watching for a direct P2P connection + message delivery (up to ${DURATION}s)...${RESET}\n"

DEADLINE=$((SECONDS + DURATION))
RESULT=""
while [ "$SECONDS" -lt "$DEADLINE" ]; do
  if grep -q "CONNECTED" "$DEMO_DIR/logs/device-a.log" 2>/dev/null \
     && grep -qF "$MESSAGE" "$DEMO_DIR/logs/device-b.log" 2>/dev/null; then
    RESULT="pass"; break
  fi
  if grep -q "FAILED" "$DEMO_DIR/logs/device-a.log" 2>/dev/null; then
    RESULT="fail"; break
  fi
  sleep 1
done

sleep 1  # let trailing log lines flush before the summary
echo ""
case "$RESULT" in
  pass) echo -e "${GREEN}${BOLD}DEMO PASSED${RESET} — device-a and device-b registered with the rendezvous server, exchanged ICE candidates/credentials, established a direct P2P connection, and delivered the message end to end." ;;
  fail) echo -e "${RED}${BOLD}DEMO FAILED${RESET} — connection reported FAILED instead of reaching CONNECTED. See logs in $DEMO_DIR/logs/." ;;
  *)    echo -e "${YELLOW}${BOLD}DEMO TIMED OUT${RESET} — no CONNECTED/FAILED observed within ${DURATION}s. See logs in $DEMO_DIR/logs/." ;;
esac
