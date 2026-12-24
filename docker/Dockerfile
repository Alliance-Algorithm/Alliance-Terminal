# Alliance-Terminal 开发、CI 与自包含打包镜像
#
# 唯一开发与构建基线：Ubuntu 24.04（GCC 13 / glibc 2.39 / Qt 6.4 / FFmpeg 6.1）
# 利用 glibc 向下兼容 + 自包含私有库打包策略，本镜像产出的发行包同时兼容 Ubuntu 24.04 与 26.04。
#
# 三个阶段：
#   base  编译与测试所需的全部 C++/Qt6/FFmpeg 依赖
#   ci    CI 测试镜像（增加本地 mosquitto broker）
#   dev   完整交互式开发、GUI 渲染、VA-API 硬解与打包工具链

ARG BASE_IMAGE=ubuntu:24.04

FROM ${BASE_IMAGE} AS base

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
        libavcodec-dev \
        libavformat-dev \
        libavutil-dev \
        libgtest-dev \
        libpaho-mqtt-dev \
        libprotobuf-dev \
        libspdlog-dev \
        libtomlplusplus-dev \
        libva-dev \
        libzstd-dev \
        ninja-build \
        pkg-config \
        protobuf-compiler \
        qml6-module-qtmultimedia \
        qml6-module-qtqml \
        qml6-module-qtqml-models \
        qml6-module-qtqml-workerscript \
        qml6-module-qtquick \
        qml6-module-qtquick-controls \
        qml6-module-qtquick-dialogs \
        qml6-module-qtquick-layouts \
        qml6-module-qtquick-shapes \
        qml6-module-qtquick-templates \
        qml6-module-qtquick-window \
        qt6-base-dev \
        qt6-declarative-dev \
        qt6-declarative-dev-tools \
        qt6-image-formats-plugins \
        qt6-multimedia-dev \
        qt6-qpa-plugins \
        qt6-svg-dev \
        qt6-wayland \
        zstd \
    && rm -rf /var/lib/apt/lists/*

ENV CCACHE_DIR=/ccache

# 任意宿主 UID 均可写 ccache 卷
RUN mkdir -p /ccache && chmod 1777 /ccache

WORKDIR /src

FROM base AS ci

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        mosquitto \
        mosquitto-clients \
    && rm -rf /var/lib/apt/lists/*

FROM ci AS dev

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        clang-format \
        clangd \
        dpkg-dev \
        ffmpeg \
        file \
        fonts-noto-cjk \
        gdb \
        intel-media-va-driver \
        libfuse2t64 \
        libgl1-mesa-dri \
        libva-drm2 \
        mesa-utils \
        mesa-va-drivers \
        patchelf \
        vainfo \
        zsh \
    && rm -rf /var/lib/apt/lists/*

# 可选安装 oh-my-zsh（网络不通时仅告警，退回普通 zsh）
ARG OMZ_REPOS="https://github.com/ohmyzsh/ohmyzsh.git https://gitee.com/mirrors/oh-my-zsh.git"
USER ubuntu
RUN mkdir -p /home/ubuntu/.local/state/alliance-terminal/run \
    && chmod 700 /home/ubuntu/.local/state/alliance-terminal/run
RUN set -e; \
    for repo in ${OMZ_REPOS}; do \
        if HOME=/home/ubuntu timeout 60 git clone --depth 1 "${repo}" /home/ubuntu/.oh-my-zsh; then \
            break; \
        fi; \
        rm -rf /home/ubuntu/.oh-my-zsh; \
    done; \
    if [ -d /home/ubuntu/.oh-my-zsh ]; then \
        cp /home/ubuntu/.oh-my-zsh/templates/zshrc.zsh-template /home/ubuntu/.zshrc \
        && sed -i 's/^plugins=.*/plugins=(git)/' /home/ubuntu/.zshrc \
        && printf '\nDISABLE_AUTO_UPDATE=true\n' >> /home/ubuntu/.zshrc; \
    else \
        echo "WARN: oh-my-zsh 克隆失败，继续使用普通 zsh；可设置 OMZ_REPOS 或代理后重试" >&2; \
    fi
USER root

RUN usermod --shell /usr/bin/zsh ubuntu

ENV SHELL=/usr/bin/zsh
