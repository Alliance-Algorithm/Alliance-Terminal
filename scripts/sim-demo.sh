#!/usr/bin/env bash
# B3 一键联调：mosquitto + referee-sim + teleop-sim + ipc-probe。
#
# --dry-run 不启动 teleop-node：ipc-probe 顶替节点的 IPC 侧，
# mosquitto_pub 顶替"任意 MQTT 客户端"发一条上行，验证 referee-sim 能收到。

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=""
duration=10
broker_port=1883
dry_run=0
keep=0

usage() {
    cat <<'EOF'
Usage: scripts/sim-demo.sh --dry-run [options]

  --dry-run            run simulators + ipc-probe, no teleop-node (B3)
  --duration SEC       run time, >= 3 (default 10)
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

if [ "$dry_run" -ne 1 ]; then
    echo "full demo needs teleop-node (B4); use --dry-run for now" >&2
    exit 2
fi
case "$duration" in
    '' | *[!0-9]*) echo "invalid --duration" >&2; exit 2 ;;
esac
if [ "$duration" -lt 3 ]; then
    echo "--duration must be >= 3" >&2
    exit 2
fi
case "$broker_port" in
    '' | *[!0-9]*) echo "invalid --broker-port" >&2; exit 2 ;;
esac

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
        if [ -x "$root/$candidate/tools/teleop_sim/teleop-sim" ]; then
            printf '%s\n' "$root/$candidate"
            return
        fi
    done
    printf '%s\n' "$root/build/dev"
}

build_dir=$(resolve_build_dir)
teleop_sim_bin="$build_dir/tools/teleop_sim/teleop-sim"
referee_sim_bin="$build_dir/tools/referee_sim/referee-sim"
ipc_probe_bin="$build_dir/tools/ipc_probe/ipc-probe"

for binary in "$teleop_sim_bin" "$referee_sim_bin" "$ipc_probe_bin"; do
    if [ ! -x "$binary" ]; then
        echo "missing binary: $binary" >&2
        echo "build first: cmake --preset dev && cmake --build --preset dev" >&2
        exit 2
    fi
done
for command in mosquitto mosquitto_pub; do
    if ! command -v "$command" >/dev/null 2>&1; then
        echo "missing command: $command (run inside the dev container)" >&2
        exit 2
    fi
done

tmp=$(mktemp -d "${TMPDIR:-/tmp}/teleop-sim-demo.XXXXXX")
socket="$tmp/control.sock"
broker_pid=""
sim_pid=""
referee_pid=""
probe_pid=""
broker_started=0

cleanup() {
    set +e
    for pid in "$probe_pid" "$sim_pid" "$referee_pid"; do
        if [ -n "$pid" ]; then
            kill "$pid" 2>/dev/null
        fi
    done
    if [ "$broker_started" -eq 1 ] && [ -n "$broker_pid" ]; then
        kill "$broker_pid" 2>/dev/null
        wait "$broker_pid" 2>/dev/null
    fi
    for pid in "$probe_pid" "$sim_pid" "$referee_pid"; do
        if [ -n "$pid" ]; then
            wait "$pid" 2>/dev/null
        fi
    done
    if [ "$keep" -eq 1 ]; then
        echo "logs kept in $tmp" >&2
    else
        rm -rf "$tmp"
    fi
}
trap cleanup EXIT INT TERM

port_open() {
    (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null
}

if port_open "$broker_port"; then
    echo "reuse MQTT broker on 127.0.0.1:$broker_port"
else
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

# 模拟器比 probe 多跑 1 s，保证 probe 先退出、结束状态仍是 active。
sim_duration=$((duration + 1))
"$referee_sim_bin" --broker "tcp://127.0.0.1:$broker_port" --duration "$sim_duration" \
    >"$tmp/referee.log" 2>&1 &
referee_pid=$!
for _ in $(seq 1 100); do
    if grep -q "connected broker=" "$tmp/referee.log" 2>/dev/null; then
        break
    fi
    if ! kill -0 "$referee_pid" 2>/dev/null; then
        echo "referee-sim exited during connect" >&2
        cat "$tmp/referee.log" >&2
        exit 2
    fi
    sleep 0.05
done
if ! grep -q "connected broker=" "$tmp/referee.log" 2>/dev/null; then
    echo "referee-sim did not connect" >&2
    cat "$tmp/referee.log" >&2
    exit 2
fi

"$teleop_sim_bin" --socket "$socket" --duration "$sim_duration" >"$tmp/teleop.log" 2>&1 &
sim_pid=$!
for _ in $(seq 1 100); do
    [ -S "$socket" ] && break
    sleep 0.05
done
if [ ! -S "$socket" ]; then
    echo "teleop-sim did not create $socket" >&2
    cat "$tmp/teleop.log" >&2
    exit 2
fi

"$ipc_probe_bin" --socket "$socket" --duration "$duration" --down-hz 50 --stats \
    >"$tmp/probe.log" 2>&1 &
probe_pid=$!

sleep 2
mosquitto_pub -p "$broker_port" -t CustomControl -n
mosquitto_pub -p "$broker_port" -t CommonCommand -q 1 -n

for pid in "$probe_pid" "$sim_pid" "$referee_pid"; do
    wait "$pid" 2>/dev/null || true
done

metric() {
    local summary=$1
    local key=$2
    printf '%s\n' "$summary" | tr ' ' '\n' | sed -n "s/^${key}=//p"
}

teleop_summary=$(grep -m1 '^SUMMARY teleop_sim ' "$tmp/teleop.log" || true)
referee_summary=$(grep -m1 '^SUMMARY referee_sim ' "$tmp/referee.log" || true)
probe_stop=$(grep -m1 'probe stop' "$tmp/probe.log" || true)

echo
echo "== teleop-sim =="
if [ -n "$teleop_summary" ]; then
    echo "$teleop_summary"
else
    echo "(no summary)"
fi
echo "== referee-sim =="
if [ -n "$referee_summary" ]; then
    echo "$referee_summary"
else
    echo "(no summary)"
fi
echo "== ipc-probe =="
if [ -n "$probe_stop" ]; then
    echo "$probe_stop"
else
    echo "(no summary)"
fi

fail=0
if [ -z "$teleop_summary" ] || [ -z "$referee_summary" ] || [ -z "$probe_stop" ]; then
    fail=1
else
    up_tx=$(metric "$teleop_summary" up_tx)
    down_rx=$(metric "$teleop_summary" down_rx)
    handshakes=$(metric "$teleop_summary" handshakes)
    down_tx=$(metric "$referee_summary" down_tx)
    up_rx=$(metric "$referee_summary" up_rx)
    up_bad=$(metric "$referee_summary" up_bad)

    min_up=$((duration * 75 * 7 / 10))
    min_down=$((duration * 50 * 5 / 10))
    min_ref=$((duration * 85 * 7 / 10))

    if [ "${up_tx:-0}" -lt "$min_up" ]; then
        echo "FAIL: teleop-sim up_tx=${up_tx:-0} < $min_up" >&2
        fail=1
    fi
    if [ "${down_rx:-0}" -lt "$min_down" ]; then
        echo "FAIL: teleop-sim down_rx=${down_rx:-0} < $min_down" >&2
        fail=1
    fi
    if [ "${handshakes:-0}" -lt 1 ]; then
        echo "FAIL: teleop-sim handshakes=${handshakes:-0}" >&2
        fail=1
    fi
    if [ "${down_tx:-0}" -lt "$min_ref" ]; then
        echo "FAIL: referee-sim down_tx=${down_tx:-0} < $min_ref" >&2
        fail=1
    fi
    if [ "${up_rx:-0}" -lt 2 ]; then
        echo "FAIL: referee-sim up_rx=${up_rx:-0} < 2" >&2
        fail=1
    fi
    if [ "${up_bad:-0}" -ne 0 ]; then
        echo "FAIL: referee-sim up_bad=${up_bad:-0}" >&2
        fail=1
    fi
    if ! printf '%s\n' "$probe_stop" | grep -q 'state=active'; then
        echo "FAIL: ipc-probe not active" >&2
        fail=1
    fi
fi

if [ "$fail" -ne 0 ]; then
    echo
    echo "--- logs ($tmp) ---" >&2
    tail -20 "$tmp/teleop.log" >&2 || true
    tail -20 "$tmp/referee.log" >&2 || true
    tail -20 "$tmp/probe.log" >&2 || true
    exit 1
fi

echo
echo "sim-demo dry-run ok"
