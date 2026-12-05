#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")" && pwd)"
BIN="/home/sus/pesok/qbitx-v040-unmodified-repro/build-debug"
DATADIR="$ROOT/unmodified-crash-datadir"
LOG="$ROOT/unmodified-crash.log"
rm -rf "$DATADIR"
mkdir -p "$DATADIR"

"$BIN/qbitx" -regtest -datadir="$DATADIR" -rpcport=19443 -port=19444 -listen=0 -fallbackfee=0.01 \
    >"$ROOT/unmodified-qbitx.stdout" 2>&1 &
PID=$!
echo "$PID" >"$ROOT/unmodified-qbitx.pid"
CLI=("$BIN/qbitx-cli" -regtest -datadir="$DATADIR" -rpcport=19443)

ready=0
for _ in $(seq 1 90); do
    if "${CLI[@]}" getblockcount >/dev/null 2>&1; then
        ready=1
        break
    fi
    if ! kill -0 "$PID" 2>/dev/null; then
        echo "node exited before RPC was ready" | tee "$LOG"
        exit 1
    fi
    sleep 0.5
done
if [[ "$ready" != 1 ]]; then
    echo "RPC did not come up" | tee "$LOG"
    kill "$PID" 2>/dev/null || true
    exit 1
fi

{
    echo "=== createwallet ==="
    "${CLI[@]}" createwallet "enc" false false "crashpass" false true
    echo "createwallet_exit=$?"
    echo "=== walletpassphrase ==="
    "${CLI[@]}" -rpcwallet=enc walletpassphrase "crashpass" 60
    echo "unlock_exit=$?"
    echo "=== getnewaddress (expected to abort the node) ==="
    "${CLI[@]}" -rpcwallet=enc getnewaddress "" pq
    echo "getnewaddress_exit=$?"
    sleep 1
    if kill -0 "$PID" 2>/dev/null; then
        echo "PROCESS_STILL_ALIVE=1"
        "${CLI[@]}" stop || true
    else
        echo "PROCESS_STILL_ALIVE=0"
        wait "$PID"
        echo "node_wait_exit=$?"
    fi
} >"$LOG" 2>&1

echo "wrote $LOG"
if [[ -f "$DATADIR/regtest/debug.log" ]]; then
    cp "$DATADIR/regtest/debug.log" "$ROOT/unmodified-crash-debug.log"
fi
