#
# 构建/测试用镜像。三个阶段：
#   base  编译与测试所需的全部依赖
#   dev   完整开发（调试器、格式化工具、本地 broker、Qt/GStreamer/VA-API）
#   ci    CI 用（只多一个 broker，供集成测试）
#
# 目标基线：Ubuntu 24.04（protobuf 3.21 / GCC 13）。

ARG BASE_IMAGE=ubuntu:24.04

FROM ${BASE_IMAGE} AS base

# 可选：把 Ubuntu 官方全球源换到可达镜像，例如
# http://mirrors.aliyun.com/ubuntu；留空则保持 ubuntu:24.04 的官方源。
ARG APT_MIRROR=""

ENV DEBIAN_FRONTEND=noninteractive

RUN if [ -n "${APT_MIRROR}" ]; then \
        for f in /etc/apt/sources.list /etc/apt/sources.list.d/ubuntu.sources; do \
            [ -f "$f" ] || continue; \
            sed -i \
                -e "s|http://archive.ubuntu.com/ubuntu|${APT_MIRROR}|g" \
                -e "s|http://security.ubuntu.com/ubuntu|${APT_MIRROR}|g" \
                "$f"; \
        done; \
        printf 'Acquire::ForceIPv4 "true";\n' > /etc/apt/apt.conf.d/99force-ipv4; \
    fi \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        ccache \
        cmake \
        git \
        libgtest-dev \
        libpaho-mqtt-dev \
        libprotobuf-dev \
        libspdlog-dev \
        libtomlplusplus-dev \
        libzstd-dev \
        ninja-build \
        pkg-config \
        protobuf-compiler \
        zstd \
    && rm -rf /var/lib/apt/lists/*

ENV CCACHE_DIR=/ccache

# 任何 uid 都能写（容器里跑的用户是宿主 uid，不一定是镜像里的用户）
RUN mkdir -p /ccache && chmod 1777 /ccache

WORKDIR /src

FROM base AS dev

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        clang-format \
        clangd \
        fonts-noto-cjk \
        gdb \
        gstreamer1.0-gl \
        gstreamer1.0-libav \
        gstreamer1.0-qt6 \
        gstreamer1.0-plugins-bad \
        gstreamer1.0-plugins-base \
        gstreamer1.0-plugins-good \
        gstreamer1.0-tools \
        gstreamer1.0-x \
        gstreamer1.0-vaapi \
        libgstreamer-plugins-base1.0-dev \
        libgstreamer1.0-dev \
        libgl1-mesa-dri \
        libva-dev \
        mesa-utils \
        mosquitto \
        mosquitto-clients \
        qml6-module-qt-labs-platform \
        qml6-module-qtcharts \
        qml6-module-qtquick \
        qml6-module-qtquick-controls \
        qml6-module-qtquick-dialogs \
        qml6-module-qtquick-layouts \
        qml6-module-qtquick-nativestyle \
        qml6-module-qtquick-shapes \
        qml6-module-qtquick-templates \
        qml6-module-qtquick-window \
        qml6-module-qtqml \
        qml6-module-qtqml-models \
        qml6-module-qtqml-workerscript \
        qt6-base-dev \
        qt6-charts-dev \
        qt6-declarative-dev \
        qt6-declarative-dev-tools \
        qt6-image-formats-plugins \
        qt6-qpa-plugins \
        qt6-quick3d-dev \
        qt6-svg-dev \
        qt6-wayland \
        vainfo \
        zsh \
    && rm -rf /var/lib/apt/lists/*

# oh-my-zsh 装给容器里的默认用户 ubuntu（uid 1000，与宿主 uid 一致）。
# 官方仓库优先，连不上就退到国内镜像；都失败时只告警，容器继续用普通 zsh。
# 可用 --build-arg OMZ_REPOS="url1 url2" 覆盖。
ARG OMZ_REPOS="https://github.com/ohmyzsh/ohmyzsh.git https://gitee.com/mirrors/oh-my-zsh.git"
USER ubuntu
RUN set -e; \
    for repo in ${OMZ_REPOS}; do \
        if HOME=/home/ubuntu timeout 60 git clone --depth 1 "${repo}" /home/ubuntu/.oh-my-zsh; then \
            break; \
        fi; \
        rm -rf /home/ubuntu/.oh-my-zsh; \
    done; \
    if [ -d /home/ubuntu/.oh-my-zsh ]; then \
        cp /home/ubuntu/.oh-my-zsh/templates/zshrc.zsh-template /home/ubuntu/.zshrc \
        && sed -i 's/^plugins=.*/plugins=(git sudo)/' /home/ubuntu/.zshrc \
        && printf '\nDISABLE_AUTO_UPDATE=true\n' >> /home/ubuntu/.zshrc; \
    else \
        echo "WARN: oh-my-zsh 克隆失败，继续使用普通 zsh；设置 OMZ_REPOS 或代理后重试" >&2; \
    fi
USER root

RUN usermod --shell /usr/bin/zsh ubuntu

ENV SHELL=/usr/bin/zsh

FROM base AS ci

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        mosquitto \
        mosquitto-clients \
    && rm -rf /var/lib/apt/lists/*
