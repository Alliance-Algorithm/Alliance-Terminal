#!/usr/bin/env bash
# 统一构建 Alliance-Terminal 开发 / CI 镜像（Ubuntu 24.04 基线）。
#
# 用法：
#   ./docker/build.sh [dev|ci|base]
#
# 可选环境变量：
#   BASE_IMAGE   覆盖基础镜像（如 docker.1ms.run/library/ubuntu:24.04）
#   APT_MIRROR   替换 Ubuntu apt 镜像源（如 http://mirrors.aliyun.com/ubuntu）
#   IMAGE_NAME   覆盖产出镜像名（默认 alliance-terminal-<target>:24.04）
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
target=${1:-dev}

case "$target" in
    base | ci | dev) ;;
    --help | -h)
        cat <<'EOF'
Usage: ./docker/build.sh [dev|ci|base]

Environment overrides:
  BASE_IMAGE   base image (default: ubuntu:24.04)
  APT_MIRROR   Ubuntu apt mirror URL (optional)
  IMAGE_NAME   target tag (default: alliance-terminal-<target>:24.04)
EOF
        exit 0
        ;;
    *)
        echo "error: unknown target '$target' (expected: base | ci | dev)" >&2
        exit 2
        ;;
esac

image=${IMAGE_NAME:-"alliance-terminal-${target}:24.04"}
build_args=(
    --target "$target"
    --file "$root/docker/Dockerfile"
    --tag "$image"
)

if [ -n "${BASE_IMAGE:-}" ]; then
    build_args+=(--build-arg "BASE_IMAGE=${BASE_IMAGE}")
fi
if [ -n "${APT_MIRROR:-}" ]; then
    build_args+=(--build-arg "APT_MIRROR=${APT_MIRROR}")
fi
if [ -n "${OMZ_REPOS:-}" ]; then
    build_args+=(--build-arg "OMZ_REPOS=${OMZ_REPOS}")
fi

echo "==> building ${image} (target=${target})"
exec docker build "${build_args[@]}" "$root"
