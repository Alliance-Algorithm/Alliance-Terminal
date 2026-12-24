#!/usr/bin/env bash
# 在开发容器或宿主中启动最小 Qt6 Quick 窗口，用于验证 GUI 显示转发。
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

for preset in dev ci release package; do
    binary="$root/build/$preset/tools/gui_smoke/gui-smoke"
    if [ -x "$binary" ]; then
        exec "$binary" "$@"
    fi
done

qml_bin=${QML_BIN:-}
if [ -n "$qml_bin" ]; then
    if ! command -v "$qml_bin" >/dev/null 2>&1 && [ ! -x "$qml_bin" ]; then
        echo "error: QML_BIN='$qml_bin' is not executable" >&2
        exit 2
    fi
else
    for candidate in qml6 /usr/lib/qt6/bin/qml /usr/lib/x86_64-linux-gnu/qt6/bin/qml /usr/lib64/qt6/bin/qml qml; do
        if command -v "$candidate" >/dev/null 2>&1; then
            qml_bin=$(command -v "$candidate")
            break
        fi
        if [ -x "$candidate" ]; then
            qml_bin=$candidate
            break
        fi
    done
fi

if [ -z "$qml_bin" ]; then
    echo "error: gui-smoke is not built and no Qt6 qml runtime was found" >&2
    echo "build with: cmake --preset dev && cmake --build --preset dev --target gui_smoke" >&2
    exit 2
fi

exec "$qml_bin" "$root/tools/gui-smoke.qml" "$@"
