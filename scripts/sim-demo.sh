#!/usr/bin/env bash
# 一键离线联调：mosquitto + referee-sim + rmcs-sim + terminal-node。
# --dry-run 不启动 terminal-node：使用 ipc-probe + mosquitto_pub 校验双侧仿真器。
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=""
duration=6
broker_port=1883
dry_run=0
keep=0

usage() {
    cat <<'EOF'
Usage: scripts/sim-demo.sh [options]

  --dry-run            simulators + ipc-probe, no terminal-node
  --duration SEC       run time, >= 3 (default 6)
  --broker-port PORT   MQTT broker port (default 1883)
  --build-dir DIR      build tree with tools (default: first of build/dev, build/ci, build/release)
  --keep               keep logs and socket directory
  --help               show this help
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --dry-run) dry_run=1 ;;
        --duration)
            shift
            [ "$#" -gt 0 ] || { echo "missing value for --duration" >&2; exit 2; }
            duration=$1
            ;;
        --broker-port)
            shift
            [ "$#" -gt 0 ] || { echo "missing value for --broker-port" >&2; exit 2; }
            broker_port=$1
            ;;
        --build-dir)
            shift
            [ "$#" -gt 0 ] || { echo "missing value for --build-dir" >&2; exit 2; }
            build_dir=$1
            ;;
        --keep) keep=1 ;;
        --help | -h) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

case "$duration" in
    '' | *[!0-9]*) echo "invalid --duration" >&2; exit 2 ;;
esac
duration=$((10#$duration))
if [ "$duration" -lt 3 ]; then
    echo "--duration must be >= 3" >&2
    exit 2
fi
case "$broker_port" in
    '' | *[!0-9]*) echo "invalid --broker-port" >&2; exit 2 ;;
esac
broker_port=$((10#$broker_port))
if [ "$broker_port" -lt 1 ] || [ "$broker_port" -gt 65535 ]; then
    echo "invalid --broker-port (1..65535)" >&2
    exit 2
fi

resolve_build_dir() {
    if [ -n "$build_dir" ]; then
        case "$build_dir" in
            /*) printf '%s\n' "$build_dir" ;;
            *) printf '%s\n' "$root/$build_dir" ;;
        esac
        return
    fi
    local candidate
    for candidate in build/dev build/ci build/release; do
        if [ -x "$root/$candidate/tools/rmcs_sim/rmcs-sim" ]; then
            printf '%s\n' "$root/$candidate"
            return
        fi
    done
    printf '%s\n' "$root/build/dev"
}

build_dir=$(resolve_build_dir)
rmcs_sim_bin="$build_dir/tools/rmcs_sim/rmcs-sim"
referee_sim_bin="$build_dir/tools/referee_sim/referee-sim"
ipc_probe_bin="$build_dir/tools/ipc_probe/ipc-probe"
node_bin="$build_dir/src/node/terminal-node"

binaries=("$rmcs_sim_bin" "$referee_sim_bin")
if [ "$dry_run" -eq 1 ]; then
    binaries+=("$ipc_probe_bin")
else
    binaries+=("$node_bin")
fi
for binary in "${binaries[@]}"; do
    if [ ! -x "$binary" ]; then
        echo "missing binary: $binary" >&2
        echo "build first: cmake --preset dev && cmake --build --preset dev" >&2
        exit 2
    fi
done
if [ "$dry_run" -eq 1 ]; then
    if ! command -v mosquitto_pub >/dev/null 2>&1; then
        echo "missing command: mosquitto_pub (run inside the dev container)" >&2
        exit 2
    fi
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/alliance-terminal-sim.XXXXXX")
socket="$tmp/control.sock"
ui_socket="$tmp/ui.sock"
broker_pid=""
sim_pid=""
referee_pid=""
probe_pid=""
node_pid=""
broker_started=0
node_rc=0

cleaned=0
stop_pid() {
    local pid=$1
    [ -n "$pid" ] || return 0
    kill "$pid" 2>/dev/null || return 0
    for _ in $(seq 1 30); do
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.05
    done
    if kill -0 "$pid" 2>/dev/null; then
        kill -9 "$pid" 2>/dev/null || true
    fi
    wait "$pid" 2>/dev/null || true
}

cleanup() {
    [ "$cleaned" -eq 0 ] || return 0
    cleaned=1
    set +e
    for pid in "$node_pid" "$probe_pid" "$sim_pid" "$referee_pid"; do
        stop_pid "$pid"
    done
    if [ "$broker_started" -eq 1 ]; then
        stop_pid "$broker_pid"
    fi
    if [ "$keep" -eq 1 ]; then
        echo "logs kept in $tmp" >&2
    else
        rm -rf "$tmp"
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

port_open() {
    (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null
}

if port_open "$broker_port"; then
    echo "reuse MQTT broker on 127.0.0.1:$broker_port"
else
    if ! command -v mosquitto >/dev/null 2>&1; then
        echo "missing command: mosquitto (run inside the dev container)" >&2
        exit 2
    fi
    cat >"$tmp/mosquitto.conf" <<EOF
listener $broker_port 127.0.0.1
allow_anonymous true
persistence false
EOF
    mosquitto -c "$tmp/mosquitto.conf" >"$tmp/broker.log" 2>&1 &
    broker_pid=$!
    broker_started=1
    for _ in $(seq 1 50); do
        port_open "$broker_port" && break
        sleep 0.1
    done
    if ! port_open "$broker_port"; then
        echo "mosquitto failed to listen on $broker_port" >&2
        cat "$tmp/broker.log" >&2
        exit 2
    fi
    echo "started MQTT broker on 127.0.0.1:$broker_port"
fi

sim_duration=$((duration + 1))
"$referee_sim_bin" --broker "tcp://127.0.0.1:$broker_port" --duration "$sim_duration" \
    >"$tmp/referee.log" 2>&1 &
referee_pid=$!
for _ in $(seq 1 100); do
    if grep -q "subscribed topics=" "$tmp/referee.log" 2>/dev/null; then
        break
    fi
    if ! kill -0 "$referee_pid" 2>/dev/null; then
        echo "referee-sim exited during connect" >&2
        cat "$tmp/referee.log" >&2
        exit 2
    fi
    sleep 0.05
done
if ! grep -q "subscribed topics=" "$tmp/referee.log" 2>/dev/null; then
    echo "referee-sim did not subscribe" >&2
    cat "$tmp/referee.log" >&2
    exit 2
fi

"$rmcs_sim_bin" --socket "$socket" --duration "$sim_duration" >"$tmp/rmcs.log" 2>&1 &
sim_pid=$!
for _ in $(seq 1 100); do
    [ -S "$socket" ] && break
    if ! kill -0 "$sim_pid" 2>/dev/null; then
        echo "rmcs-sim exited before creating $socket" >&2
        cat "$tmp/rmcs.log" >&2
        exit 2
    fi
    sleep 0.05
done
if [ ! -S "$socket" ]; then
    echo "rmcs-sim did not create $socket" >&2
    cat "$tmp/rmcs.log" >&2
    exit 2
fi

if [ "$dry_run" -eq 1 ]; then
    "$ipc_probe_bin" --socket "$socket" --duration "$duration" --down-hz 50 --stats \
        >"$tmp/probe.log" 2>&1 &
    probe_pid=$!

    sleep 2
    mosquitto_pub -h 127.0.0.1 -p "$broker_port" -t CustomControl -n
    mosquitto_pub -h 127.0.0.1 -p "$broker_port" -t CommonCommand -q 1 -n

    wait "$probe_pid" || node_rc=$?
    probe_pid=""
    wait "$sim_pid" 2>/dev/null || true
    sim_pid=""
    wait "$referee_pid" 2>/dev/null || true
    referee_pid=""
else
    "$node_bin" --socket "$socket" --ui-socket "$ui_socket" \
        --broker "tcp://127.0.0.1:$broker_port" \
        --session-root "$tmp/sessions" --record-mode off --client-id 1 \
        --duration "$duration" >"$tmp/node.log" 2>&1 &
    node_pid=$!
    wait "$node_pid" || node_rc=$?
    node_pid=""
    wait "$sim_pid" 2>/dev/null || true
    sim_pid=""
    wait "$referee_pid" 2>/dev/null || true
    referee_pid=""
fi

metric() {
    local summary=$1
    local key=$2
    printf '%s\n' "$summary" | tr ' ' '\n' | sed -n "s/^${key}=//p"
}

rmcs_summary=$(grep -m1 '^SUMMARY rmcs_sim ' "$tmp/rmcs.log" || true)
referee_summary=$(grep -m1 '^SUMMARY referee_sim ' "$tmp/referee.log" || true)
probe_stop=""
if [ "$dry_run" -eq 1 ]; then
    probe_stop=$(grep -m1 'probe stop' "$tmp/probe.log" || true)
fi

echo
echo "== rmcs-sim =="
echo "${rmcs_summary:-(no summary)}"
echo "== referee-sim =="
echo "${referee_summary:-(no summary)}"
if [ "$dry_run" -eq 1 ]; then
    echo "== ipc-probe =="
    echo "${probe_stop:-(no summary)}"
else
    echo "== terminal-node (tail) =="
    if [ -f "$tmp/node.log" ]; then
        tail -3 "$tmp/node.log" || true
    else
        echo "(no log)"
    fi
fi

fail=0
if [ -z "$rmcs_summary" ] || [ -z "$referee_summary" ]; then
    fail=1
else
    up_tx=$(metric "$rmcs_summary" up_tx)
    down_rx=$(metric "$rmcs_summary" down_rx)
    down_bad=$(metric "$rmcs_summary" down_bad)
    handshakes=$(metric "$rmcs_summary" handshakes)
    down_tx=$(metric "$referee_summary" down_tx)
    up_rx=$(metric "$referee_summary" up_rx)
    up_bad=$(metric "$referee_summary" up_bad)

    min_up=$((duration * 75 * 7 / 10))
    min_down=$((duration * 50 * 5 / 10))
    min_ref=$((duration * 85 * 7 / 10))
    min_up_rx=2
    if [ "$dry_run" -eq 0 ]; then
        min_up_rx=$((duration * 75 * 5 / 10))
    fi

    if [ "${up_tx:-0}" -lt "$min_up" ]; then
        echo "FAIL: rmcs-sim up_tx=${up_tx:-0} < $min_up" >&2
        fail=1
    fi
    if [ "${down_rx:-0}" -lt "$min_down" ]; then
        echo "FAIL: rmcs-sim down_rx=${down_rx:-0} < $min_down" >&2
        fail=1
    fi
    if [ "${down_bad:-0}" -ne 0 ]; then
        echo "FAIL: rmcs-sim down_bad=${down_bad:-0}" >&2
        fail=1
    fi
    if [ "${handshakes:-0}" -lt 1 ]; then
        echo "FAIL: rmcs-sim handshakes=${handshakes:-0}" >&2
        fail=1
    fi
    if [ "${down_tx:-0}" -lt "$min_ref" ]; then
        echo "FAIL: referee-sim down_tx=${down_tx:-0} < $min_ref" >&2
        fail=1
    fi
    if [ "${up_rx:-0}" -lt "$min_up_rx" ]; then
        echo "FAIL: referee-sim up_rx=${up_rx:-0} < $min_up_rx" >&2
        fail=1
    fi
    if [ "${up_bad:-0}" -ne 0 ]; then
        echo "FAIL: referee-sim up_bad=${up_bad:-0}" >&2
        fail=1
    fi

    if [ "$dry_run" -eq 1 ]; then
        if ! printf '%s\n' "$probe_stop" | grep -q 'state=active'; then
            echo "FAIL: ipc-probe not active" >&2
            fail=1
        fi
        if [ "$node_rc" -ne 0 ]; then
            echo "FAIL: ipc-probe exit=$node_rc" >&2
            fail=1
        fi
    elif [ "$node_rc" -ne 0 ]; then
        echo "FAIL: terminal-node exit=$node_rc" >&2
        fail=1
    fi
fi

if [ "$fail" -ne 0 ]; then
    echo
    echo "--- logs ($tmp) ---" >&2
    tail -20 "$tmp/rmcs.log" >&2 || true
    tail -20 "$tmp/referee.log" >&2 || true
    if [ "$dry_run" -eq 1 ]; then
        tail -20 "$tmp/probe.log" >&2 || true
    else
        tail -40 "$tmp/node.log" >&2 || true
    fi
    exit 1
fi

echo
if [ "$dry_run" -eq 1 ]; then
    echo "sim-demo dry-run ok"
else
    echo "sim-demo ok"
fi
