#!/usr/bin/env bash
# 用户级安装：teleop-node systemd --user 服务 + teleop-client 桌面程序与托盘入口。
#
# 不安装系统包、不使用 root；只写当前用户目录。
# 目标环境：Ubuntu 24.04 桌面（Qt 6.4 / QML 运行库），systemd --user 可用。

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=""
autostart=0
enable_service=1

usage() {
    cat <<'EOF'
Usage: scripts/install-user.sh [options]

  --build-dir DIR    build tree containing src/node/teleop-node and src/app/teleop-client
                     (default: first of build/dev, build/ci, build/release)
  --autostart        also create ~/.config/autostart/teleop-client.desktop
  --no-enable        install files but do not enable/restart teleop-node.service
  --help             show this help

This script installs into ~/.local and ~/.config; it never uses sudo.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --build-dir)
            shift
            [ "$#" -gt 0 ] || { echo "missing value for --build-dir" >&2; exit 2; }
            build_dir=$1
            ;;
        --autostart) autostart=1 ;;
        --no-enable) enable_service=0 ;;
        --help | -h) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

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
        if [ -x "$root/$candidate/src/app/teleop-client" ] \
            && [ -x "$root/$candidate/src/node/teleop-node" ]; then
            printf '%s\n' "$root/$candidate"
            return
        fi
    done
    printf '%s\n' "$root/build/dev"
}

build_dir=$(resolve_build_dir)
node_bin="$build_dir/src/node/teleop-node"
client_bin="$build_dir/src/app/teleop-client"
ui_source="$root/src/ui/qml"

for path in "$node_bin" "$client_bin"; do
    if [ ! -x "$path" ]; then
        echo "missing binary: $path" >&2
        echo "build first: cmake --preset dev && cmake --build --preset dev" >&2
        exit 2
    fi
done
if [ ! -f "$ui_source/main.qml" ]; then
    echo "missing UI sources: $ui_source" >&2
    exit 2
fi

if [ -n "${XDG_DATA_HOME:-}" ]; then data_home=$XDG_DATA_HOME; else data_home="$HOME/.local/share"; fi
if [ -n "${XDG_CONFIG_HOME:-}" ]; then config_home=$XDG_CONFIG_HOME; else config_home="$HOME/.config"; fi

bin_dir="$HOME/.local/bin"
ui_dir="$data_home/teleop/ui"
icon_dir="$data_home/icons/hicolor/256x256/apps"
applications_dir="$data_home/applications"
autostart_dir="$config_home/autostart"
service_dir="$config_home/systemd/user"

install -d "$bin_dir" "$ui_dir" "$icon_dir" "$applications_dir" "$service_dir"
install -Dm755 "$node_bin" "$bin_dir/teleop-node"
install -Dm755 "$client_bin" "$bin_dir/teleop-client"
cp -R "$ui_source/." "$ui_dir/"
install -Dm644 "$root/src/ui/icons/teleop-client.png" "$icon_dir/teleop-client.png"
install -Dm644 "$root/packaging/systemd/teleop-node.service" \
    "$service_dir/teleop-node.service"

node_config="$HOME/.config/teleop/node.toml"
if [ -e "$node_config" ]; then
    echo "keep existing $node_config"
else
    install -Dm644 "$root/packaging/config/node.toml.example" "$node_config"
    echo "installed $node_config (edit broker/client_id for the target robot)"
fi

desktop_template="$root/packaging/desktop/teleop-client.desktop.in"
write_desktop() {
    local target=$1
    local extra=${2:-}
    sed -e "s|@EXEC@|$bin_dir/teleop-client|g" \
        -e "s|@ICON@|$icon_dir/teleop-client.png|g" \
        "$desktop_template" >"$target"
    if [ -n "$extra" ]; then printf '%s\n' "$extra" >>"$target"; fi
}

write_desktop "$applications_dir/teleop-client.desktop"
if [ "$autostart" -eq 1 ]; then
    install -d "$autostart_dir"
    write_desktop "$autostart_dir/teleop-client.desktop" "X-GNOME-Autostart-enabled=true"
fi

if command -v systemctl >/dev/null 2>&1; then
    if ! systemctl --user daemon-reload; then
        echo "warning: systemctl --user daemon-reload failed; service not enabled" >&2
        enable_service=0
    fi
    if [ "$enable_service" -eq 1 ]; then
        systemctl --user enable teleop-node
        systemctl --user restart teleop-node
    fi
else
    echo "warning: systemctl not found; install files are present but service was not enabled" >&2
fi

if command -v ldd >/dev/null 2>&1; then
    for binary in teleop-node teleop-client; do
        missing=$(ldd "$bin_dir/$binary" 2>/dev/null | awk '/not found/ {print $1}' | paste -sd, -)
        if [ -n "$missing" ]; then
            echo "warning: $binary has missing runtime libraries: $missing" >&2
            echo "          install the Ubuntu 24.04 runtime packages for those libraries." >&2
        fi
    done
fi

cat <<EOF
installed:
  node          $bin_dir/teleop-node
  client        $bin_dir/teleop-client
  qml           $ui_dir
  config        $node_config
  unit          $service_dir/teleop-node.service
  desktop       $applications_dir/teleop-client.desktop

next:
  systemctl --user status teleop-node
  journalctl --user -u teleop-node -f
  ~/.local/bin/teleop-client
EOF
