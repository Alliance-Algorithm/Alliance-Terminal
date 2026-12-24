# Alliance-Terminal v1 施工计划

> 本计划面向 `Alliance-Terminal` v1 完整重构落地，依据需求基线 [refactor-plan.md](refactor-plan.md) 与技术方案 [architecture-design.md](architecture-design.md) 制定。采用**垂直切片 + 风险前置**策略，每完成一个阶段均可独立构建、跑通离线仿真与自动化验收。

---

## 阶段总览与里程碑依赖

```text
M0 工程骨架与容器基线
 └──► M1 协议库 + 通信核心 (terminal-node 基础与配置热更新)
       ├──► M2 图传全链路 (UDP重组 + 后台MKV直录 + VA-API/QVideoSink渲染)
       │     └──► M5 主界面同步回放 (时间线索引 + 进度条Seek + 磁盘保护)
       └──► M3 前端桌面壳 + 双画板自定义布局 + 统一卡片宿主
             └──► M4 内置业务卡片 (图传/只读地图/性能买弹) + 免编译 Mod 体系
                   └──► M5 主界面同步回放集成
                         └──► M6 三种发行打包 (.deb/.tar.gz/AppImage) + 双基线全量验收
```

> **明确不在 v1 施工范围内（后期项目）**：离线导出带 UI / HUD 的视频成片。

---

## M0：工程骨架、命名统一与 Ubuntu 24.04 容器基线

**目标**：建立干净的 `new-terminal` 代码骨架与可复现的 Ubuntu 24.04 单一开发容器，彻底去除 `teleop` 命名。

- **主要工作**：
  1. 初始化 CMake 工程结构（C++20、编译告警策略、预设 `dev` / `ci` / `release`），确立 `terminal-node`、`terminal-client`、`rm_proto`、`terminal_ipc` 目录与命名规范。
  2. 构建基于 **Ubuntu 24.04** 的多阶段 `Dockerfile`（FFmpeg + Qt6 Multimedia/QML 依赖，移除不需要的 GStreamer 重量依赖）与统一脚本 `docker/build.sh`、`docker/dev-shell.sh --gui`。
  3. 完善容器 GUI 透传（X11/Wayland 权限、`/dev/dri` 硬件与软渲染回退、非 `1000` UID 稳定 `HOME` 目录、宿主机 RMCS socket 目录挂载参数）。
- **验收标准**：
  - 可通过 `./docker/build.sh` 完成 Ubuntu 24.04 开发镜像构建；
  - `./docker/dev-shell.sh --gui` 可弹出最小 Qt6/QML 冒烟窗口。

---

## M1：协议真源、通信守护进程核心与配置热更新

**目标**：迁移并重构 v0 已验证的通信与本地链路能力，补齐连接配置热修改与新 UDS/UI 协议。

- **主要工作**：
  1. 迁移 `proto/rm/terminal.proto`、`proto/topics.inc`、`rm_proto` 编解码库与 `terminal_ipc`（`SOCK_SEQPACKET` + 32B 帧头 + `SO_PEERCRED`）。
  2. 整理 `control.sock` 协议（允许与 RMCS 终端桥同步调整）与 `ui.sock` 协议（新增通用连接配置更新、低磁盘警告、图传健康度字段）。
  3. 实现 `terminal-node` 核心：优先级调度（RMCS 上行 > UI 7 路指令 > 下行展示/录制）、MQTT 断连清队列与异步句柄退役、无 RMCS 降级运行、异步日志与健康度采样。
  4. 实现统一可写配置与原子持久化（支持运行期热修改 `ClientID`、MQTT Broker、图传端口、本地 UDS 路径并立即自动重连，失败回滚）。
  5. 迁移并适配离线仿真与测试工具：`rmcs-sim`（含故障注入）、`referee-sim`、`ipc-probe` 及对应单元/集成测试。
- **验收标准**：
  - 单元与集成测试全部通过（含端到端、无 RMCS 降级、断连防补发旧指令）；
  - 通过测试客户端运行期修改 `ClientID`、Broker 地址、UDS 路径后可自动重连生效且重启后保持持久化。

---

## M2：图传全链路（UDP 重组 + 后台 MKV 直录 + 前端低延迟解码渲染）

**目标**：尽早攻克本轮重构难度最高、耦合最深的图传与直录链路，确保低延迟与后台独立录制成立。

- **主要工作**：
  1. **测试源先行**：实现 `video-sim`（生成 HEVC Annex-B 测试流，按官方 8 字节头 ≤1400 B 分片发送 UDP 3334，支持丢包、乱序、16 位帧号回绕、码率波动故障注入）。
  2. **`terminal-node` 图传收包与推送**：
     - 独立线程 + `recvmmsg()` 批量收包（8 MiB 缓冲）+ 无锁预分配环形重组池；
     - 严格分片校验、模 `2^16` 迟到过滤、短超时/帧号推进淘汰残帧；
     - NAL 头轻量扫描：缓存 `VPS/SPS/PPS`、标记 `IRAP(16..21)`；
     - 开设独立 `video.sock` 向前端单向推送完整 HEVC 访问单元，新连接/重连自动补发参数集，拥塞时按关键帧丢旧保新。
  3. **后台统一同步录制（方案 4 录制侧）**：
     - 改造录制模块：同一会话目录同步落盘 `video.mkv`（FFmpeg `libavformat` 零重编码 Remux，使用 `t_mono_ns` 真实 PTS，从首个 IRAP 起录）+ `mqtt_up/down.pb.zst` + `manifest.json`；
     - 实现按 `GameStatus` 开赛自动新建会话文件、手动启停、切换 `ClientID` 不中断录制（写 Marker）；
     - 加入 `statvfs` 磁盘空间周期检测（预警推送 + 红线安全停录封盘）；更新 `record-dump` 工具校验 MKV + `.pb.zst`。
  4. **前端解码与渲染组件**：
     - 独立解码线程使用 FFmpeg `libavcodec`（**不走 `av_parser_parse2`**，直接送完整访问单元），优先 VA-API 硬解、自动回退 `FF_THREAD_SLICE` + `LOW_DELAY` 软解；
     - 输出 NV12/YUV420P 至 Qt6 `QVideoSink` / `VideoOutput`（GPU 转 RGB、缩放及可选 180° 旋转）；
     - 统计首包→组帧→转发→解码→上屏延迟 p50/p99。
- **验收标准**：
  - 连接 `video-sim` 实测 1080p60 稳定流畅，本机端到端处理延迟显著低于 `EGA-Client` 基线；
  - 模拟前端强杀与重连期间，`terminal-node` 的 `video.mkv` 与 MQTT 录制完全不中断，且前端重连后迅速恢复画面；
  - 模拟 `SIGKILL` 杀掉 `terminal-node` 后，已落盘的 `video.mkv` 与 `.pb.zst` 仍可用播放器与 `record-dump` 正常读取；
  - 模拟低磁盘空间可正确触发预警和红线安全封盘。

---

## M3：前端桌面壳子与双画板自定义布局引擎

**目标**：落地桌面基础设施、三级启动兜底，以及经过原型验证的双画板自定义布局框架。

- **主要工作**：
  1. 迁移并升级桌面壳子：系统托盘、单实例唤回、关闭主窗口最小化到托盘、比赛中停服/退出高危确认、低磁盘弹窗提示。
  2. 实现**三级启动兜底**：直连 `ui.sock` → `systemd --user` 拉起 → 无 `systemd`（容器 / AppImage 便携模式）时直启本地 `terminal-node`。
  3. 实现统一 `CardHost` 与 **网格拼接画板（`grid`）**：`24×14` 栅格、拖拽移动、右下角缩放、实时预览的挤开/挤压/互换/防重叠逻辑、布局 JSON 持久化与一键恢复默认。
  4. 实现 **图传叠加画板（`hud`）**：16:9 图传底层视口 + 内部 `0.0..1.0` 归一化坐标卡片层 + 磁吸对齐辅助线 + 单卡透明度调节 + 一键恢复默认。
  5. 实现设置中心基础页：画板样式切换、手动开关布局编辑模式（正常态防误拖，编辑态蒙层屏蔽内部点击）、连接参数热修改与持久化、`ClientID` 切换。
- **验收标准**：
  - 两种画板均可顺畅编辑、持久化、恢复默认，窗口缩放与无边框全屏下网格与 HUD 均不错位；
  - 容器无 `systemd` 环境下运行 `terminal-client` 可自动拉起 `terminal-node` 并正常工作。

---

## M4：内置业务卡片与免编译 Mod 卡片体系

**目标**：补齐首期全部业务卡片与可落地的第三方 Mod 生态闭环。

- **主要工作**：
  1. **内置标准卡片迁移与新增**（全部基于统一 Card 契约实现）：
     - 图传画面卡（接入 M2 渲染管线 + 可选 180° 旋转）；
     - 只读战术地图卡（定义赛季地图包 `maps/<season>/` 底图 + 坐标标定 JSON，支持红蓝视角翻转、机器人位置/朝向、雷达目标、哨兵路径）；
     - 对局与建筑血量卡、己方/敌方机器人状态卡、链路健康度摘要卡；
     - 战术操作卡（性能体系选择 + 远程买弹，接入 `PUBLISH` 与 ACK 状态反馈）；
     - 独立健康度详情窗与 23 路下行原始消息调试窗。
  2. **免编译 Mod 体系**：
     - 实现 Mod 扫描器（`$XDG_DATA_HOME/alliance-terminal/mods/`）与 `manifest.json` 校验；
     - 实现按 `modId` 隔离的 `ModApiProxy`（响应式只读数据 + `CustomByteBlock` 字节辅助 + 7 条白名单/权限门禁的 `sendCommand` + `api.storage` 独立持久化）；
     - 实现单卡片 `CardHost` 错误隔离（报错占位卡含行号 + 重载/禁用、`clip: true` 裁剪、分 Mod 控制台日志收集）；
     - 实现启动崩溃安全模式守卫（`startup_guard`）；
     - 实现设置内「Mod 管理」栏（启停、权限展示、热重载 `clearComponentCache`、打开目录、可选 `.zip` 导入）；
     - 编写 2 个官方示例 Mod（只读解析 `CustomByteBlock` + 触发 `CommonCommand`）与开发者速查文档。
- **验收标准**：
  - 性能选择与买弹指令经 `referee-sim` 端到端验证通过，编辑模式与断连态均被正确拦截；
  - 放入示例 Mod 目录即可免编译生效，修改 QML 后点热重载即时刷新；
  - 故意放入语法错误/运行报错 Mod 仅在单卡槽报错隔离，不影响其余卡片与通信控制链路。

---

## M5：主界面同步回放集成

**目标**：打通“录制 → 主界面按时间轴同步复盘”的完整闭环。

- **主要工作**：
  1. 前端数据层解耦为 `LiveSource` 与 `PlaybackSource`，支持主界面一键打开录制会话目录切入回放模式（及随时退出回到实时模式）。
  2. 实现回放引擎：
     - 打开会话时加载 `manifest.json` + `mqtt_down.pb.zst`，构建时间线与每 10 秒状态检查点快照；
     - 复用 M2 的 FFmpeg 解码器与 `QVideoSink` 解码 `video.mkv`；
     - 主界面底部出现简洁回放条（播放/暂停 + 进度条拖动 Seek），拖动时同步 Seek 视频关键帧并基于检查点毫秒级重建 23 路遥测状态、地图、Buff 与 `ClientID` 视角；
     - 强制 `isPlayback = true`，全链路锁死上行发送；支持在回放状态下自由切换画板样式与卡片布局复盘。
- **验收标准**：
  - 使用 M2 录制的一局包含 `ClientID` 切换与断连事件的模拟比赛会话，在主界面前后任意拖动进度条，画面、血量、地图、阵营视角严格同步无残留错乱；
  - 回放期间触发内置操作卡或 Mod 发送指令全部被底层静默拦截。

---

## M6：自包含发行打包与 Ubuntu 24.04 / 26.04 全量验收

**目标**：在 Ubuntu 24.04 单一构建环境中产出通吃 Ubuntu 24.04 与 26.04 的三种发行包，并完成双系统与容器兜底全量验收。

- **主要工作**：
  1. **统一自包含 Bundle 收集**：在 24.04 构建环境中产出带 `$ORIGIN` `RPATH` 的自包含应用目录（含双二进制、Qt6/QML6/FFmpeg/Protobuf/Paho/zstd 私有库、内置卡片与默认赛季地图包），作为三种发行包的共同输入。
  2. **`.deb` 打包**：封装单一通用 `.deb`，安装自包含目录至 `/opt/alliance-terminal/`，仅声明底层稳定系统库依赖，并安装 `/usr/bin` 入口、`.desktop`、图标与 `systemd --user` 单元。
  3. **`.tar.gz` 压缩包**：封装同一份自包含目录与免 `sudo` 的 `install-user.sh`（装至 `~/.local/`，不要求用户额外 `apt` 装运行库）。
  4. **`AppImage` 打包（方案 A）**：
     - 基于自包含目录编写双入口 `AppRun`（默认前端、`--node` 后端）；
     - 实现首次运行集成向导（复制到 `~/.local/bin/Alliance-Terminal.AppImage` 并注册 `terminal-node.service` + `.desktop`，或选择免安装便携运行）。
  5. **全量验收矩阵**：
     - 在 Ubuntu 24.04 与 Ubuntu 26.04（实机或干净的裸 `ubuntu:26.04` 环境）上分别验证同一套 `.deb`、`.tar.gz`、`AppImage`（集成模式 + 便携模式）的安装与运行；
     - 模拟非基线环境验证：克隆仓库 → `docker/build.sh` → `docker/dev-shell.sh --gui` 容器内编译并同时拉起双进程打开 GUI + 连接宿主机模拟 UDS 项目；
     - 运行全套单测、集成测、无头 GUI 冒烟测与长时间稳定性压测（控制延迟、图传帧率、录制封盘完整性）。

---

## 阶段验收核对表

| 里程碑 | 关键交付物 | 核心通过条件 |
|---|---|---|
| **M0** | CMake 骨架、Ubuntu 24.04 容器脚本 | 24.04 开发镜像可构建，容器内可弹 GUI |
| **M1** | `rm_proto`、`terminal_ipc`、`terminal-node`、热配置、模拟器 | 通信全套测试通过，连接参数热改立即重连生效 |
| **M2** | `video-sim`、UDP 重组、后台 MKV 直录、`QVideoSink` 解码渲染 | 1080p60 低延迟出画，前端崩溃/进程强杀不丢录、不坏文件 |
| **M3** | 桌面壳子、三级启动兜底、`grid` & `hud` 双画板 | 拖拽/挤开/互换/透明度/锁定均顺滑，无 `systemd` 可自动拉起双进程 |
| **M4** | 全套内置卡片、只读赛季地图、免编译 Mod 体系与管理栏 | 性能/买弹端到端可用，Mod 热重载与错误隔离验证通过 |
| **M5** | 主界面进度条同步回放 | 任意拖动进度条画面与遥测/视角严丝合缝，上行严格锁定 |
| **M6** | 自包含 Bundle、`.deb`、`.tar.gz`、`AppImage`、容器兜底全量验收 | 24.04 构建出的同一套包在 Ubuntu 24.04 & 26.04 及容器兜底均实测通过 |
