# Alliance-Terminal v1 技术架构与实现方案

> 本文档整理自需求基线 [refactor-plan.md](refactor-plan.md) 及多轮技术选型讨论，作为 `Alliance-Terminal` v1 重构的总体技术方案与模块契约基准。

---

## 1. 总体定位、命名规范与运行约束

- **项目名称**：`Alliance-Terminal`（全仓停用 `teleop` 命名）。
- **核心进程与产物命名**：
  - 后端通信守护进程：`terminal-node`（`systemd --user` 单元：`terminal-node.service`）
  - 桌面前端进程：`terminal-client`
  - 协议与基础库：`rm_proto`、`terminal_ipc`
  - 配套仿真/诊断工具：`rmcs-sim`、`referee-sim`、`video-sim`、`ipc-probe`、`record-dump`
- **目录与路径约定（遵循 XDG）**：
  - 配置目录：`$XDG_CONFIG_HOME/alliance-terminal/`（`node.toml`、`client.json`、`layout.json`、`mod-data/<mod-id>.json`）
  - 状态与运行目录：`$XDG_STATE_HOME/alliance-terminal/`（`run/rmcs/control.sock`、`run/ui.sock`、`run/video.sock`、`terminal-client.lock`、`run/terminal-client.sock`）
  - 数据目录：`$XDG_DATA_HOME/alliance-terminal/`（`sessions/`、`mods/`、`maps/`）
- **平台与基线**：仅支持 Linux；官方测试与打包基线为 **Ubuntu 24.04** 与 **Ubuntu 26.04**；暂不考虑 NVIDIA 独显容器兼容；前端单主窗口（不支持多屏拆分）。

---

## 2. 系统总体架构与进程协作

### 2.1 双进程职责边界

```text
                       ┌──────────────────────────────────────────────────────────┐
                       │                  terminal-node (常驻守护进程)               │
                       │                                                          │
 本地控制项目 (RMCS) ◄──┼──► UDS control.sock (SEQPACKET + UID校验)                 │
                       │         │  (最高优先级：最新单槽)                           │
 裁判系统 MQTT Broker◄──┼──► Paho MQTTAsync (23路下行 / 8路上行, 断连清队列退役句柄)   │
                       │         │                                                │
 图传 UDP :3334 ───────┼──► 独立图传线程 (recvmmsg + 严格重组 + NAL扫描/VPS缓存)      │
                       │         ├──► 独立录制线程 (video.mkv + mqtt_*.pb.zst +     │
                       │         │                  manifest.json + statvfs检测)   │
                       │         └──► UDS video.sock (单向推送HEVC AU, 断连补VPS)    │
                       │                                                          │
                       │    UDS ui.sock (单UI连接: 23路单槽下行/健康度/录制状态/命令)  │
                       └──────────────────────────┬───────────────────────────────┘
                                                  │ ui.sock + video.sock
                       ┌──────────────────────────▼───────────────────────────────┐
                       │                terminal-client (Qt6 / QML 桌面端)          │
                       │  • 托盘常驻 / 单实例唤回 / 比赛中关闭高危确认                │
                       │  • 数据源抽象: LiveSource ↔ PlaybackSource (主界面进度条回放)│
                       │  • FFmpeg解码(VA-API优先/软解回退) → QVideoSink GPU渲染     │
                       │  • 双画板引擎 (网格拼接 / 16:9图传叠加HUD) + 统一卡片宿主    │
                       │  • 免编译 Mod 加载器 + ModApiProxy 沙盒 + 崩溃安全模式      │
                       └──────────────────────────────────────────────────────────┘
```

### 2.2 三级启动兜底机制（统一宿主机、AppImage 与容器）

前端 `terminal-client` 启动后按以下三级策略连接 `terminal-node`，无需针对环境分叉业务逻辑：

1. **直连优先**：立即尝试连接 `ui.sock`（若 `systemd` 或用户已手动启动 `terminal-node`，直接进入 `Active`）。
2. **`systemd --user` 拉起**：若连不上且检测到宿主机 `systemd --user` 可用且已安装 `terminal-node.service`，调用 `systemctl --user start terminal-node` 并等待就绪。
3. **直启子进程兜底**：若无 `systemd --user`（如 Docker 容器内）或处于 AppImage 免安装便携模式，前端直接以普通进程拉起同目录/包内的 `terminal-node`（退出桌面应用时按需优雅停止）。

---

## 3. 通信进程核心设计（`terminal-node`）

### 3.1 协议单一真源与本地链路
- 沿用 v0 的 `proto/rm/terminal.proto` + `proto/topics.inc`（32 条官方协议单一真源），前端、后端、录制、模拟器共用 `rm_proto` 编解码与元数据表。
- 不实现 `KeyboardMouseControl` 采集与发送。
- 与本地控制项目（RMCS 终端桥）的 `control.sock` 允许同步演进，保留 `AF_UNIX` + `SOCK_SEQPACKET`、32 字节帧头、`SO_PEERCRED` 对端 UID 校验、指数退避重连及无 RMCS 降级运行。

### 3.2 主循环优先级与防误发护栏
- 主循环采用 `epoll` + `signalfd`，显式调度优先级：**RMCS 控制上行（`CustomControl` 单槽最新值） > UI 上行指令（7 条白名单通道，有界 FIFO + 限速） > UI 下行单槽推送与健康度汇总**。
- MQTT 断连时立即清空 UI 上行指令队列，并在后台线程彻底退役旧 Paho 句柄，杜绝重连后补发过期指令。

### 3.3 配置热修改与原子持久化
- 所有可调连接参数（`ClientID`、MQTT Broker URI、图传 UDP 端口、本地 UDS 路径）统一由 `terminal-node` 维护并通过原子写盘（写临时文件 → `fsync` → `rename` → 目录 `fsync`）持久化到 `node.toml`（失败可回滚至快照）。
- 前端设置修改保存后通过 `ui.sock` 下发配置更新命令，`terminal-node` 校验参数、原子落盘后立即触发对应链路安全重连（切换 `ClientID` / 重连 MQTT / 重绑 UDP 端口 / 重连 `control.sock`），并通过延迟/异步 ACK 通知前端生效结果。
- **关键约束**：修改 `ClientID` 与连接参数期间**不中断正在进行的录制**，仅在录制流中写入事件 Marker（如 `MARKER_CLIENT_ID_CHANGED`）。

---

## 4. 图传接收、后台直录与主界面回放方案

### 4.1 UDP 图传接收与低延迟重组（对比 `EGA-Client` 优化）
基于官方 8 字节大端头（`frame_id: u16`、`frag_index: u16`、`frame_bytes: u32`，单包 ≤ 1400 B、载荷 ≤ 1392 B，重组结果为 HEVC Annex-B 访问单元），针对 `EGA-Client` 实测实现中的延迟与稳定性瓶颈做如下定向优化：

| 环节 | `EGA-Client` 现状 | `Alliance-Terminal` 优化方案 |
|---|---|---|
| 线程与收包 | UDP 收包、解码、`sws_scale`、每帧同步日志全串在同一 `QThread` | `terminal-node` 独立图传线程，原生 `recvmmsg()` 批量收包（8 MiB `SO_RCVBUF`），零热路径同步文本日志 |
| 内存与锁 | 每包 `QByteArray` 分配 + `QMap` 红黑树 + 冗余锁 | 单线程无锁固定槽位环形重组池（预分配缓冲），大幅降低 p99 尾延迟 |
| 重组校验与恢复 | `>= totalBytes` 宽松判齐；500 ms 超时；迟到分片未实际去重 | 模 `2^16` 已完成帧滑窗滤除迟到分片；严格校验 `0..k` 连续且精确等于 `frame_bytes`；新帧号领先 >2–3 帧或 50–80 ms 立即淘汰残帧 |
| 解码输入 | 先经 `av_parser_parse2`（引入 ~1 帧 / 16.7 ms 排队延迟） | 已精确重组完整访问单元，**跳过 `av_parser_parse2`**，直接构造 `AVPacket` 送 `avcodec_send_packet` |
| 解码与像素路径 | 纯 CPU 软解 + CPU `sws_scale` 转 BGRA + GUI 线程 CPU `QImage::scaled()` | **FFmpeg VA-API 核显硬解优先**（无硬解回退 `FF_THREAD_SLICE` + `AV_CODEC_FLAG_LOW_DELAY` 软解）→ 直接输出 NV12/YUV420P 到 **Qt6 `QVideoSink`**，由 GPU 着色器一次性完成 YUV→RGB、缩放及可选 180° 旋转 |
| 突发积压处理 | 积压多帧逐帧转图并抛 GUI 覆盖 | 积压队列中若出现新 `IRAP(16..21)` 立即跳帧清零积压；连解多帧仅提交最新帧上屏 |

- **参数集缓存与无缝恢复**：图传线程轻量扫描 NAL 头，缓存最新 `VPS(32)/SPS(33)/PPS(34)` 与 `IRAP(16..21)` 标记。前端刚连上或崩溃重启连上 `video.sock` 时，`terminal-node` 自动先行注入缓存参数集，前端等下一个 IRAP 即可在百毫秒级恢复画面。
- **延迟可观测性**：全链路保留首包→组帧→转发→解码→上屏的分阶段单调钟打点，在内存环形缓冲计算 p50/p99 上报健康度面板。

### 4.2 独立于前端的同步内录（方案 4）
录制模块由 `terminal-node` 独立写盘线程托管，**前端未打开或中途崩溃重启均不中断**。单个会话目录结构：

```text
sessions/YYYYMMDD_HHMMSS/
├── manifest.json       # 单调钟/墙钟对齐基线、协议版本、ClientID变更/断连事件、丢包与统计
├── video.mkv           # 原始 HEVC Annex-B 零重编码直录（Matroska 流式封装）
├── mqtt_up.pb.zst      # 上行控制与指令流（zstd 流式压缩）
└── mqtt_down.pb.zst    # 下行 23 路遥测与 marker 流（zstd 流式压缩）
```

- **为何选 `.mkv`（FFmpeg `libavformat` 零重编码 Remux）**：
  - 零重编码，CPU 占用极低，画质无损，普通播放器（VLC / mpv）可直接播放；
  - 以收到帧时的 `t_mono_ns - session_start_mono_ns` 作为真实 PTS 写入，原生支持可变帧率（VFR）与断流空洞，与 MQTT 数据天然严丝合缝对齐；
  - 起录或切分新文件时自动补写缓存的 `VPS/SPS/PPS` 并从首个 `IRAP` 关键帧开始写，避免片头花屏；
  - 按 Cluster 持续落盘，异常断电/崩溃后已写盘部分仍可读可播；正常停录写 Cues 索引表以支持快速 Seek。
- **触发规则与磁盘保护**：
  - 支持手动启停 + 按比赛状态自动开始录制（`terminal-node` 轻量解析 `GameStatus.current_stage`，检测到进入比赛阶段时自动封盘旧会话并新建独立会话目录）；
  - 切换 `ClientID` 不中断录制，仅追加 `MARKER_CLIENT_ID_CHANGED`；
  - 写盘线程定时 `statvfs` 检查剩余空间：低于预警阈值（默认 2 GiB）推送前端弹窗提醒；低于安全红线（默认 200 MiB）自动安全封盘停录并强提示；
  - 有界队列满时宁可丢弃录制帧也绝不阻塞控制与图传主路径。

### 4.3 主界面同步回放（仅进度条控制）
- 前端抽象统一数据源接口 `TelemetryVideoSource`，实现 `LiveSource`（连接 `ui.sock` + `video.sock`）和 `PlaybackSource`（读取本地会话目录），所有内置卡片与第三方 Mod 卡片完全无感知复用。
- 回放模式锁定 `api.system.isPlayback = true`，底层 C++ 拦截一切上行指令发送。
- **进度条 Seek 精确状态重建**：打开会话时解压 `mqtt_down.pb.zst` 为内存时间线，并每隔约 10 秒预建状态检查点快照（含 23 路最新值、当前 `ClientID`、观察血量上限、活跃 Buff）。拖动进度条时：
  1. 视频通过 `av_seek_frame` 跳至目标 PTS 前最近关键帧并快速解码步进到目标帧（复用同一个 FFmpeg 解码器 + `QVideoSink`）；
  2. 遥测数据直接恢复目标时刻前最近的 10 秒快照并快速重放增量记录至目标时刻（< 1 ms），保证任意前后拖动后血量、地图、Buff 与红蓝视角 100% 准确。
- **后期规划**：离线导出带 UI/HUD 的视频成片明确列为 v1 之后的后期增强项。

---

## 5. 前端双画板、内置卡片与 Mod 体系（`terminal-client`）

### 5.1 统一卡片抽象与双画板布局
所有可见面板（内置与第三方 Mod）均遵循同一套 Card 契约，由 `CardHost` 统一托管。设置中支持切换两种画板样式，两种画板各自持久化当前布局并支持一键恢复默认预设：

1. **网格拼接画板（`grid`）**
   - 逻辑栅格默认 `24 × 14`，每张卡片持久化 `{ id, col, row, colSpan, rowSpan }`，窗口任意缩放时等比自适应，图传卡片内部自动保持 16:9 居中。
   - 编辑模式下支持实时预览拖拽与右下角缩放，重合策略支持 **挤开 / 挤压**（移动连锁挤开 + 满屏缩放自动挤压相邻卡片至最小尺寸）、**互换位置**（优先保尺寸换位，其次完整槽位互换）与 **禁止重叠**。
   - 默认预设对应 v0 经典多区布局。
2. **图传叠加画板（`hud`）**
   - 底层严格 16:9 图传视口（非 16:9 窗口四周黑边），上层 HUD 卡片锚定在 **16:9 视频区域内部**，以 `0.0 ~ 1.0` 归一化坐标存储 `{ id, x, y, w, h, opacity }`，保证不同分辨率与无边框全屏下位置不偏移。
   - 编辑模式下提供边缘/中线磁吸对齐辅助线与单卡透明度调节。
   - 默认预设对应 v0 图传为主叠加 HUD 布局。
3. **防误触锁定**：正常运行时卡片不可拖动；仅在设置中手动启用「修改布局」后显示顶部编辑栏与半透明蒙层，蒙层完全拦截卡片内部点击防止误触发上行指令。

### 5.2 首期内置卡片清单
- **图传画面卡**：绑定 `VideoOutput` / `QVideoSink`，支持严格 16:9 适配、实时码率/帧率角标、可选 180° 画面旋转（适配倒装相机）。
- **只读战术地图卡**：支持按赛季更换底图包（目录 `$XDG_DATA_HOME/alliance-terminal/maps/<season>/`，包含底图图片与 `map.json` 场地米制坐标标定），自动按红蓝视角翻转，实时渲染双方机器人坐标/朝向（`RobotPosition`）、雷达点（`RadarInfoToClient`）与哨兵路径（`RobotPathPlanInfo`）。
- **对局信息与建筑血量卡**：己方/敌方基地与前哨站血量及护盾呼吸态、阶段倒计时、经济、伤害与 CP 比分。
- **己方 / 敌方机器人状态卡**：1/3/4/7 号血量、低血量/阵亡状态、余弹与自动过期 Buff 标签。
- **战术操作卡（首期上行指令）**：发射/底盘性能体系选择（`RobotPerformanceSelectionCommand`）与远程买弹（`CommonCommand`），展示限速与通信进程 ACK 反馈。
- **链路健康度与原始消息视图**：沿用 v0 能力（健康度摘要卡 + 独立健康度详情窗 + 23 路下行原始解码调试窗）。

### 5.3 免编译第三方 Mod 卡片体系
- **目录规范**：扫描 `$XDG_DATA_HOME/alliance-terminal/mods/<mod-id>/`，最小包仅需 `manifest.json` + `Main.qml`（可携带本地 JS 与静态资源）。
  - `manifest.json` 声明：`id`、`name`、`version`、`author`、`apiVersion`、`modes`（`grid`/`hud`）、`entry`（或 `gridEntry`/`hudEntry`）、最小/默认尺寸、以及上行权限 `permissions`（如 `["send:CommonCommand"]`）。
- **受控沙盒 API（每 Mod 独立 `ModApiProxy`）**：
  - 只读响应式数据：`api.self`、`api.match`、`api.robots`、`api.raw`（全部 23 条下行解码对象，对 `CustomByteBlock` 提供字节数组/二进制视图辅助）、`api.system`、`api.theme`、`api.card`；
  - 受控上行发送：`api.sendCommand(topicName, fieldsObj, callback)` —— C++ 侧强制四道校验（7 条官方 UI 上行白名单 + manifest 权限声明 + 非编辑/非回放态 + 后端限速队列）；
  - 独立配置存储：`api.storage.get/set`，按 `modId` 隔离落盘至 `mod-data/<mod-id>.json`。
- **热重载、管理栏与错误隔离**：
  - 设置单开「Mod 管理」栏：展示元信息、权限标签、启用/禁用开关、报错详情与分 Mod 日志、打开 Mod 目录、支持 `.zip` Mod 包导入与**免重启热重载**（卸载 `Loader` → `clearComponentCache()` → 重载）；
  - 语法/加载/运行异常在 `CardHost` 内被捕获并降级为带文件行号的红色错误占位卡（外层强制 `clip: true`），绝不影响其他卡片与通信进程；
  - 前端启动写入轻量 `startup_guard` 标记，若上次启用第三方 Mod 导致异常闪退，下次启动弹出「安全模式」提示一键禁用第三方 Mod 启动。

---

## 6. 发行打包与开发容器兜底方案

### 6.1 统一自包含构建与三种发行形态（单 24.04 构建通吃 Ubuntu 24.04 / 26.04）

- **构建基线策略**：仅维护 **Ubuntu 24.04** 作为唯一的开发与构建容器基线。利用 Linux `glibc` 严格向下兼容的特性，在 24.04 中构建出一份统一的**自包含应用包目录**（携带 Qt6 / QML6 / FFmpeg / Protobuf / Paho / zstd 等易变第三方私有 `.so`，通过 `$ORIGIN` `RPATH` 优先加载自身私有库，仅依赖宿主机长期稳定的底层系统库如 `libc6`、`libgl1`、`libx11-6`、`libwayland-client0`、`libva2`）。
- 一次构建即可将同一份自包含产物分别封装为以下三种发行文件，均**直接兼容 Ubuntu 24.04 与 Ubuntu 26.04**，避免跨版本第三方动态库 SONAME 升级冲突：

| 发行形式 | 目标场景 | 关键实现要点 |
|---|---|---|
| **`.deb` 安装包** | Ubuntu 24.04 / 26.04 标准安装 | 单一通用 `.deb`，将自包含目录安装至 `/opt/alliance-terminal/`，仅声明稳定底层系统库依赖；同步安装 `/usr/bin` 入口、`.desktop`、图标与 `systemd --user` 单元 |
| **`.tar.gz` 压缩包** | 免 `sudo` 用户级安装 | 打包自包含目录（含私有 `lib/`、内置卡片、默认赛季地图）与 `install-user.sh`，装至 `~/.local/` 与 `~/.config/`，无需用户额外通过 `apt` 手动装运行库 |
| **`AppImage`（方案 A）** | 单文件分发 / 免安装便携或一键集成 | `AppRun` 双入口：直接运行启 `terminal-client`，传 `--node` 以同一份内置库启 `terminal-node`；首次运行引导可选「安装集成到 `~/.local/bin/Alliance-Terminal.AppImage` 并注册 `systemd --user`（`ExecStart=...AppImage --node`）」或「免安装便携运行（走三级启动兜底）」；统一依赖 FFmpeg 避免 GStreamer 插件打包陷阱 |

### 6.2 容器开发与未覆盖发行版兜底方案
- 仅维护一套基于 **Ubuntu 24.04** 的多阶段 `Dockerfile`（`base` / `dev` / `ci`，支持国内镜像源参数），配套统一 `docker/build.sh` 与 `docker/dev-shell.sh --gui`。
- **GUI 与双进程完整运行**：
  - `dev-shell.sh --gui` 自动透传 X11/Wayland 凭证与 `/dev/dri`（无 DRI 自动退回软渲染与 FFmpeg 软解），自动兼容非 `1000` UID 的持久化可写 `HOME`/XDG 目录；
  - 容器内无 `systemd` 时，前端依赖「三级启动兜底」直接拉起 `terminal-node`，实现一条命令在容器中同时跑起双进程并弹出完整界面；
  - 提供 `--host-rmcs`（或自动探测）挂载宿主机 RMCS 控制 socket 目录，支持容器内软件直连宿主机运行的另一个本地 UDS 项目。
- **26.04 验收方式**：日常开发与打包无需 26.04 开发镜像；仅在发版验收阶段于 Ubuntu 26.04 实机或干净的裸 `ubuntu:26.04` 环境中验证三种包的安装与运行。
