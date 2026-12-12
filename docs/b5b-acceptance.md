# B5b 前端开发环境验收记录（已执行）

| 项 | 内容 |
|---|---|
| 文档版本 | v1.0 |
| 状态 | **已执行并通过**（B5b-dev） |
| 日期 | 2026-12-12 |
| 范围 | 26.04 开发机上的 `teleop-dev:24.04` 容器：Qt/QML 软件窗口、Wayland/X11、VS Code devcontainer、Qt/GStreamer/CJK 依赖、测试套件 |
| 不包含 | GPU 硬件解码、目标机 AppImage/deb —— 这些属于目标原生运行环境，不在 B5b-dev 记录内 |

> 本文只记录**实际执行过**的步骤和观察结果；没有未执行的计划项。

---

## 1. 环境

| 项 | 值 |
|---|---|
| 开发机 | Ubuntu **26.04.1 LTS**，内核 `7.0.0-44-generic` |
| GPU | Intel UHD（`lspci` 可见），但**没有 `/dev/dri`** |
| Docker | 29.9.2，rootful |
| 开发镜像 | `teleop-dev:24.04`，`sha256:6ae5454bdb4aa8b7af2eb7fd9ab925c81666e63f260b61cf718b4c6ba6e6f4b3`（2026-12-04 构建） |
| 容器内 Qt | **6.4.2** |
| 容器内 GStreamer | **1.24.2** |
| 工作区 | `/home/pigeon/Workspace/Alliance/Alliance-Terminal` |

---

## 2. 镜像与工具

### 2.1 镜像

```bash
docker image inspect teleop-dev:24.04 \
  --format '{{.Id}} {{.Created}}'
```

观察：

```text
sha256:6ae5454bdb4aa8b7af2eb7fd9ab925c81666e63f260b61cf718b4c6ba6e6f4b3 2026-12-04T02:32:14.634396107+08:00
```

结果：**PASS**

### 2.2 Qt / GStreamer / CJK

```bash
docker run --rm teleop-dev:24.04 bash -lc '
  qmake6 -query QT_VERSION
  gst-inspect-1.0 --version | head -2
  for e in qml6glsink avdec_h265 x265enc vah265dec; do
    printf "%-14s " "$e"
    gst-inspect-1.0 "$e" >/dev/null 2>&1 && echo yes || echo no
  done
  fc-list :lang=zh | head -3
'
```

观察：

```text
6.4.2
gst-inspect-1.0 version 1.24.2
GStreamer 1.24.2
qml6glsink     yes
avdec_h265     yes
x265enc        yes
vah265dec      no
/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc: Noto Serif CJK SC:style=Bold
...
```

结果：Qt、GStreamer、`qml6glsink`、`avdec_h265`、`x265enc`、CJK 字体均 **PASS**。
`vah265dec` 为 `no` 是开发机没有 `/dev/dri` 的预期结果，不属于 B5b-dev 的失败项。

---

## 3. GUI 窗口

### 3.1 Wayland

```bash
TELEOP_QT_PLATFORM=wayland \
  ./docker/dev-shell.sh --gui -- bash -lc '
    echo QPA=$QT_QPA_PLATFORM
    timeout 5 ./scripts/gui-smoke.sh 2>&1
  '
```

观察：

```text
QPA=wayland
MESA: error: ZINK: vkCreateInstance failed (VK_ERROR_INCOMPATIBLE_DRIVER)
qml: gui-smoke window ready
```

结果：**PASS**（窗口创建并进入事件循环；`timeout` 结束是预期）。

### 3.2 X11 / xcb

```bash
TELEOP_QT_PLATFORM=xcb \
  ./docker/dev-shell.sh --gui -- bash -lc '
    echo QPA=$QT_QPA_PLATFORM
    timeout 5 ./scripts/gui-smoke.sh 2>&1
  '
```

观察：

```text
QPA=xcb
MESA: error: Failed to query drm device.
qml: gui-smoke window ready
```

结果：**PASS**。

### 3.3 QSG 渲染器

```bash
./docker/dev-shell.sh --gui -- bash -lc '
  QSG_INFO=1 timeout 5 ./scripts/gui-smoke.sh 2>&1
'
```

观察（关键行）：

```text
qt.scenegraph.general: Using QRhi with backend OpenGL
qml: gui-smoke window ready
qt.rhi.general: OpenGL VENDOR: Mesa RENDERER: llvmpipe (LLVM 20.1.2, 256 bits) VERSION: 4.5 ...
```

结果：**PASS（软件渲染）**。开发机没有 `/dev/dri`，`llvmpipe` 是预期值；不要求非 llvmpipe。

---

## 4. VS Code devcontainer

容器名：`dazzling_hodgkin`（`vsc-alliance-terminal-...-uid`）。

```bash
docker exec dazzling_hodgkin bash -lc '
  cd /home/pigeon/Workspace/Alliance/Alliance-Terminal
  QSG_INFO=1 timeout 6 ./scripts/gui-smoke.sh 2>&1
'
```

观察（关键行）：

```text
MESA: error: ZINK: vkCreateInstance failed (VK_ERROR_INCOMPATIBLE_DRIVER)
qml: gui-smoke window ready
qt.rhi.general: OpenGL VENDOR: Mesa RENDERER: llvmpipe (LLVM 20.1.2, 256 bits) VERSION: 4.5 ...
```

结果：**PASS**。devcontainer 使用 Wayland 环境变量，窗口可创建。

---

## 5. 测试套件

```bash
./docker/dev-shell.sh -- bash -lc '
  cmake --build --preset dev -j$(nproc) && ctest --preset dev
'
```

观察：

```text
100% tests passed, 0 tests failed out of 20

Label Time Summary:
integration    =  13.00 sec*proc (4 tests)

Total Test time (real) =  14.37 sec
```

结果：**PASS（20/20）**。

---

## 6. 结论

| 验收项 | 结果 |
|---|---|
| `teleop-dev:24.04` 镜像 | ✅ |
| Qt 6.4.2 / GStreamer 1.24.2 | ✅ |
| `qml6glsink` / `avdec_h265` / `x265enc` | ✅ |
| CJK 字体 | ✅ |
| Wayland 软件窗口 | ✅ |
| X11/xcb 软件窗口 | ✅ |
| QSG 软件渲染（llvmpipe，预期） | ✅ |
| VS Code devcontainer 窗口 | ✅ |
| `ctest --preset dev` | ✅ 20/20 |

**B5b-dev：通过。**
开发机保持单一 `teleop-dev:24.04` 镜像；B5b 验收不新增 GPU stage，也不把目标机容器作为验收环境。
