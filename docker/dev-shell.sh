#!/usr/bin/env bash
# 进入 Alliance-Terminal 开发容器（Ubuntu 24.04），支持 GUI 显示转发与宿主 RMCS UDS 挂载。
#
# 特性：
#   1. 源码同路径挂载（确保 compile_commands.json 宿主与容器一致）；
#   2. 容器内以宿主 uid:gid 运行，避免构建产物归属 root；
#   3. 非 1000 UID 自动挂载持久化 HOME 目录，确保 XDG 配置/socket 路径稳定；
#   4. --gui 支持 X11/Wayland 透传与 /dev/dri 核显硬件加速（无 DRI 自动软渲染）；
#   5. --host-rmcs 支持挂载宿主机 RMCS 控制 socket 目录，便于容器内直连宿主本地项目。
#
# 用法：
#   ./docker/dev-shell.sh                              # 普通开发 shell
#   ./docker/dev-shell.sh --gui                        # 挂宿主显示（有 /dev/dri 自动启用硬解/渲染）
#   ./docker/dev-shell.sh --gui --gpu                  # 强制要求 /dev/dri
#   ./docker/dev-shell.sh --gui --host-rmcs            # 额外挂载宿主机 RMCS 控制 socket 目录
#   ./docker/dev-shell.sh -- <command...>              # 在容器内执行单条命令
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
image=${TERMINAL_IMAGE:-alliance-terminal-dev:24.04}
ccache_volume=${TERMINAL_CCACHE_VOLUME:-alliance-terminal-ccache}

usage() {
    cat <<'EOF'
Usage: ./docker/dev-shell.sh [--gui] [--gpu] [--host-rmcs[=DIR]] [--] [command...]

  --gui                expose host X11/Wayland display to container;
                       mount /dev/dri when present, otherwise fall back to software rendering
  --gpu                require /dev/dri (implies --gui); fail if no DRI device exists
  --host-rmcs[=DIR]    mount host RMCS control socket directory into container state dir
                       (default: ${XDG_STATE_HOME:-$HOME/.local/state}/alliance-terminal/run/rmcs)
  --help               show this help
EOF
}

gui=0
gpu=0
host_rmcs=0
host_rmcs_dir=""

while [ "$#" -gt 0 ]; do
    case "$1" in
        --gui) gui=1 ;;
        --gpu) gui=1; gpu=1 ;;
        --host-rmcs) host_rmcs=1 ;;
        --host-rmcs=*) host_rmcs=1; host_rmcs_dir=${1#*=} ;;
        --help | -h) usage; exit 0 ;;
        --) shift; break ;;
        *) break ;;
    esac
    shift
done

if [ "$#" -eq 0 ]; then
    set -- zsh
fi

tty_flag=()
if [ -t 0 ] && [ -t 1 ]; then
    tty_flag=(-t)
fi

uid=$(id -u)
gid=$(id -g)

run_args=(
    --rm -i "${tty_flag[@]}" --init
    --network=host
    --user "${uid}:${gid}"
    --env CCACHE_DIR=/ccache
    --volume "${root}:${root}"
    --volume "${ccache_volume}:/ccache"
    --workdir "${root}"
)

# 稳定可写 HOME：uid=1000 复用镜像 /home/ubuntu；其他 UID 挂载持久化缓存目录，避免落入易失 /tmp
if [ "$uid" -eq 1000 ]; then
    container_home=/home/ubuntu
else
    host_cache=${XDG_CACHE_HOME:-"${HOME}/.cache"}
    persistent_home="${host_cache}/alliance-terminal/container-home-${uid}"
    mkdir -p "${persistent_home}/.local/state/alliance-terminal/run"
    chmod 700 "${persistent_home}/.local/state/alliance-terminal/run"
    container_home="/home/terminal-user"
    run_args+=(--volume "${persistent_home}:${container_home}")
fi
run_args+=(--env "HOME=${container_home}")

# 挂载宿主机 RMCS UDS 目录（用于容器兜底运行或联调宿主机本地控制项目）
if [ "$host_rmcs" -eq 1 ]; then
    if [ -z "$host_rmcs_dir" ]; then
        host_state=${XDG_STATE_HOME:-"${HOME}/.local/state"}
        host_rmcs_dir="${host_state}/alliance-terminal/run/rmcs"
    fi
    mkdir -p "$host_rmcs_dir"
    host_rmcs_dir=$(cd "$host_rmcs_dir" && pwd)
    container_rmcs_dir="${container_home}/.local/state/alliance-terminal/run/rmcs"
    run_args+=(--volume "${host_rmcs_dir}:${container_rmcs_dir}")
fi

if [ "$gui" -eq 1 ]; then
    if [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
        echo "error: --gui needs DISPLAY or WAYLAND_DISPLAY on the host" >&2
        exit 2
    fi

    run_args+=(--shm-size=1g)

    if [ -d /tmp/.X11-unix ]; then
        run_args+=(--volume /tmp/.X11-unix:/tmp/.X11-unix)
    elif [ -n "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
        echo "warning: DISPLAY is set but /tmp/.X11-unix is missing" >&2
    fi

    if [ -n "${XDG_RUNTIME_DIR:-}" ] && [ -d "${XDG_RUNTIME_DIR}" ]; then
        run_args+=(--volume "${XDG_RUNTIME_DIR}:${XDG_RUNTIME_DIR}")
        run_args+=(--env XDG_RUNTIME_DIR)
    else
        echo "warning: XDG_RUNTIME_DIR is unset or missing; Wayland/DBus may fail" >&2
    fi

    for env_name in DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS XAUTHORITY \
                    XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP XDG_SESSION_TYPE; do
        if [ -n "${!env_name:-}" ]; then
            run_args+=(--env "${env_name}")
        fi
    done

    # Ubuntu 宿主机默认启用 docker-default AppArmor 策略，会拦截容器连接宿主机 Session D-Bus
    # 导致 Qt6 QDBusTrayIcon 无法注册 StatusNotifierItem/dbusmenu 原生托盘菜单；
    # 仅在本地 --gui 模式且宿主机存在 Session D-Bus 时放开该容器的 AppArmor 限制。
    if [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ] \
       && [ -r /sys/module/apparmor/parameters/enabled ] \
       && [ "$(cat /sys/module/apparmor/parameters/enabled 2>/dev/null || true)" = "Y" ]; then
        run_args+=(--security-opt apparmor=unconfined)
    fi

    if [ -n "${XAUTHORITY:-}" ] && [ -f "${XAUTHORITY}" ]; then
        case "${XAUTHORITY}" in
            "${XDG_RUNTIME_DIR:-/nonexistent}"/*) ;;
            *) run_args+=(--volume "${XAUTHORITY}:${XAUTHORITY}:ro") ;;
        esac
    fi

    qpa=${TERMINAL_QT_PLATFORM:-}
    if [ -z "$qpa" ]; then
        if [ -n "${DISPLAY:-}" ] && [ -d /tmp/.X11-unix ]; then
            qpa=xcb
        elif [ -n "${WAYLAND_DISPLAY:-}" ]; then
            qpa=wayland
        else
            qpa=xcb
        fi
    fi
    run_args+=(--env "QT_QPA_PLATFORM=${qpa}")

    declare -A seen_gids=()
    dri_devices=0
    for node in /dev/dri/renderD* /dev/dri/card*; do
        [ -e "$node" ] || continue
        run_args+=(--device="${node}")
        dri_devices=$((dri_devices + 1))
        dev_gid=$(stat -c '%g' "$node")
        if [ -z "${seen_gids[$dev_gid]:-}" ]; then
            seen_gids[$dev_gid]=1
            run_args+=(--group-add "$dev_gid")
        fi
    done

    if [ "$dri_devices" -eq 0 ]; then
        if [ "$gpu" -eq 1 ]; then
            echo "error: --gpu requested but no /dev/dri device nodes are available" >&2
            exit 2
        fi
        echo "warning: no /dev/dri device nodes; GUI will use software rendering" >&2
    fi
fi

exec docker run "${run_args[@]}" "$image" "$@"
