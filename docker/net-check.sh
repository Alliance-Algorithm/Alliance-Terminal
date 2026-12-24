#!/usr/bin/env bash
# 诊断 docker build 拉取基础镜像的网络连通性（只读，不修改宿主配置）。
set -uo pipefail

proxy=${1:-${https_proxy:-${HTTPS_PROXY:-http://127.0.0.1:7890}}}
mirror=${MIRROR:-https://docker.1ms.run}

hr() { printf '\n=== %s ===\n' "$1"; }

probe() {
    local url=$1 px=${2:-} code rc
    if [ -n "$px" ]; then
        code=$(curl --noproxy '' -x "$px" -s -o /dev/null -w '%{http_code}' -m 15 "$url" 2>/dev/null)
    else
        code=$(curl --noproxy '*' -s -o /dev/null -w '%{http_code}' -m 15 "$url" 2>/dev/null)
    fi
    rc=$?
    printf '%s %s\n' "${code:-000}" "$rc"
}

hr "环境"
printf 'arch   : %s\n' "$(uname -m)"
printf 'docker : %s\n' "$(docker version --format '{{.Server.Version}}' 2>/dev/null || echo 'unavailable')"
printf 'proxy  : %s\n' "$proxy"

hr "1. 直连 Docker Hub"
read -r code rc <<<"$(probe https://registry-1.docker.io/v2/)"
printf 'HTTP %s (curl rc=%s)\n' "$code" "$rc"
direct_ok=0
[ "$code" = "401" ] && direct_ok=1

hr "2. 经代理访问 Docker Hub"
read -r code rc <<<"$(probe https://registry-1.docker.io/v2/ "$proxy")"
printf 'HTTP %s (curl rc=%s)\n' "$code" "$rc"
proxy_ok=0
[ "$code" = "401" ] && proxy_ok=1

hr "3. 访问镜像源对照组"
read -r code rc <<<"$(probe "$mirror/v2/" "$proxy")"
printf '%s => HTTP %s (curl rc=%s)\n' "$mirror" "$code" "$rc"
mirror_ok=0
([ "$code" = "401" ] || [ "$code" = "200" ]) && mirror_ok=1

hr "结论"
if [ "$direct_ok" = 1 ]; then
    echo "直连 Docker Hub 正常，可直接执行：./docker/build.sh dev"
elif [ "$proxy_ok" = 1 ]; then
    echo "代理可达 Docker Hub；请确认 dockerd 已配置代理（docker info | grep -i proxy）。"
elif [ "$mirror_ok" = 1 ]; then
    echo "建议走镜像源构建："
    echo "  BASE_IMAGE=docker.1ms.run/library/ubuntu:24.04 APT_MIRROR=http://mirrors.aliyun.com/ubuntu ./docker/build.sh dev"
else
    echo "直连、代理与镜像源均不可达，请检查本机网络或代理配置。"
fi
