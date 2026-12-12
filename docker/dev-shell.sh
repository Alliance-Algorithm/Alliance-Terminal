#!/usr/bin/env bash
# 进入开发容器（zsh + oh-my-zsh）。
#
# 两条硬性要求：
#   1. 源码必须**同路径**挂载（容器内外同一个绝对路径），否则 compile_commands.json
#      里写的是容器路径，宿主上的编辑器会找不到头文件。
#   2. 容器内 uid 必须等于宿主 uid，构建产物才不会变成 root 所有。
#
# 不设 CPU 配额：cgroup 配额会造成几十毫秒级停顿，对 60 fps 是致命的。
#
# 用法：
#   ./docker/dev-shell.sh                 # 普通开发 shell
#   ./docker/dev-shell.sh --gui           # 挂宿主显示；有 /dev/dri 时自动挂 GPU
#   ./docker/dev-shell.sh --gui --gpu     # 强制要求 /dev/dri，缺失则失败
#   ./docker/dev-shell.sh -- <command>    # 在容器里执行命令
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
image=${TELEOP_IMAGE:-teleop-dev:24.04}
ccache_volume=${TELEOP_CCACHE_VOLUME:-teleop-ccache}

usage() {
    cat <<'EOF'
Usage: dev-shell.sh [--gui] [--gpu] [--] [command...]

  --gui   expose the host X11/Wayland display to the container;
          mount /dev/dri when present, otherwise use software rendering
  --gpu   require /dev/dri (implies --gui); fail if the host has no DRI device
  --help  show this help
EOF
}

gui=0
gpu=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --gui) gui=1 ;;
        --gpu) gui=1; gpu=1 ;;
        --help | -h) usage; exit 0 ;;
        --) shift; break ;;
        *) break ;;
    esac
    shift
done

# 镜像里的默认用户是 ubuntu(1000)，oh-my-zsh 装在它的 home 下
if [ "$(id -u)" -eq 1000 ]; then
    container_home=/home/ubuntu
else
    container_home=/tmp
fi

if [ "$#" -eq 0 ]; then
    set -- zsh
fi

# -t 只在真正的终端里加；从脚本里调用（无 TTY）时只保留 -i
tty_flag=()
if [ -t 0 ] && [ -t 1 ]; then
    tty_flag=(-t)
fi

run_args=(--rm -i "${tty_flag[@]}" --init \
    --network=host \
    --user "$(id -u):$(id -g)" \
    --env "HOME=${container_home}" \
    --env CCACHE_DIR=/ccache \
    --volume "${root}:${root}" \
    --volume "${ccache_volume}:/ccache" \
    --workdir "${root}")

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

    for env_name in DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS XAUTHORITY; do
        if [ -n "${!env_name:-}" ]; then
            run_args+=(--env "${env_name}")
        fi
    done

    # XAUTHORITY 通常就在 XDG_RUNTIME_DIR 下；不在时单独挂载。
    if [ -n "${XAUTHORITY:-}" ] && [ -f "${XAUTHORITY}" ]; then
        case "${XAUTHORITY}" in
            "${XDG_RUNTIME_DIR:-/nonexistent}"/*) ;;
            *) run_args+=(--volume "${XAUTHORITY}:${XAUTHORITY}:ro") ;;
        esac
    fi

    qpa=${TELEOP_QT_PLATFORM:-}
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
        gid=$(stat -c '%g' "$node")
        if [ -z "${seen_gids[$gid]:-}" ]; then
            seen_gids[$gid]=1
            run_args+=(--group-add "$gid")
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
