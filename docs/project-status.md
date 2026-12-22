# 项目现状（从实现推断）

> **当前最准确结论（2026-12-22）**  
> 客户端仓库已完成通信进程侧 B0–B4b、开发环境 B5a/B5b 和前端壳 M3a，并在其上落地 **M3 前端先行增量**（`dev/ui` 最新提交 `346edbf`，2026-12-21）：主仪表盘、23 路下行消息小窗、ClientID 切换。  
> **最新代码在 24.04 开发容器通过 25/25 测试；但 M3a 的 24.04 目标机 systemd/托盘验收尚未执行，最新前端增量也没有目标机实机验收。**  
> **最新前端增量尚未写入施工计划；I0 runtime / 桥仓 D5 仍挂起。按施工计划，下一编码批次仍是 M0 图传 spike，目前只有未入库的协议反推文档，没有图传实现代码。**

| 项 | 内容 |
|---|---|
| 文档版本 | v1.1 |
| 基准日期 | 2026-12-22 |
| 代码基准 | `dev/ui` @ `346edbf`；工作区未提交项见 §1.2 |
| 工作环境 | 当前开发机 Ubuntu 26.04.1 LTS，无 `/dev/dri`；验收目标为 Ubuntu 24.04 |
| 证据优先级 | **代码、测试、构建产物 > 施工计划/架构文档 > README 摘要**；本文就是按前者重新核对的 |
| 不建议把它当作 | 架构决策文档、施工标准或完整的验收记录 |

> 本文是状态快照，不是需求或验收规范。发生冲突时，协议/架构/施工计划决定“应该怎样”，本文决定“根据当前实现看实际到了哪里”。

---

## 0. 一页结论

| 问题 | 结论 |
|---|---|
| 现在在哪一步 | **M3a + M3 前端先行增量代码完成；24.04 目标机验收待执行。按计划下一编码批次是 M0，但 M0 代码未开始。** |
| 通信进程侧 | B0–B4b 已完成：协议、IPC、MQTT、录制、UI link server、clientID、录制控制、模拟器、systemd unit 都已落地。 |
| 前端侧 | M3a 最小壳 + `346edbf` 的主仪表盘、23 路下行消息小窗、ClientID 切换已实现；界面设计与字段映射见 [前端界面设计](teleop-client-ui-design.md)。 |
| 前端完整功能 | **未完成/待收口**：视频、地图、中央预留区；前端 7 条指令、录制启停、Qt Charts、主题/`panels.json`。主仪表盘、消息窗和 ClientID 切换已完成；旧计划项与新 UI 设计的范围冲突见 §5.3。 |
| 数据/视频录制 | 数据录制已完成；**视频录制未做**；数据录制滚动保留、健康度落盘也未做。 |
| 当前挂起 | **I0 runtime / 桥 D5**，原因仍是 RMCS 生产作者组件和 `CustomByteBlock` 下游消费未完成。 |
| 当前未验收 | M3a 与最新前端增量在 24.04 目标机的 systemd/托盘/界面实机验收、`publish` p99、runtime V4–V7、30 min/24 h 长稳等。 |
| 当前代码状态 | 24.04 开发容器内 Debug 25/25、Release + `-Werror` 25/25、关闭前端 24/24；最新 `346edbf` 未推送，GitHub Actions 没有对应该提交的运行结果。 |
| 分支/合并状态 | `dev/ui` 比 `main` 多 9 个提交，尚未合并；`346edbf` 领先 `origin/dev/ui` 1 个提交。 |

---

## 1. 验证基线

### 1.1 本文依据的本地验证

| 验证 | 结果 |
|---|---|
| `build/ui-dev`（Ubuntu 24.04 dev 容器，Debug，含前端）`ctest` | **25/25 通过** |
| `build/verify-ci`（Ubuntu 24.04 dev 容器，Release + `-Werror`，含前端）`ctest` | **25/25 通过** |
| `build/verify-lean`（Ubuntu 24.04 dev 容器，Release + `-Werror`，`TELEOP_BUILD_FRONTEND=OFF`）`ctest` | **24/24 通过** |
| `ui_smoke`（offscreen / `QT_QUICK_BACKEND=software`） | 通过；只验证 QML 加载，不验证完整界面交互 |
| 新增 `test_dashboard_model` | 3 个用例通过；覆盖仪表盘映射、阵营/占领视角、机器人卡/Buff 和消息格式化 |
| `integration_ui_link`（真实 `teleop-node` + `referee-sim`） | 通过；覆盖握手、23 路数据、录制启停、指令、clientID 持久化；不经过 QML |
| 24.04 目标机的 systemd / 托盘 / 主界面 | **未执行，待验收** |
| 最新提交的 GitHub Actions | **未产生**；`346edbf` 尚未推送 |

当前证明的是“代码在 24.04 开发容器里能构建、能连接、能测试”，**不是**“已在 24.04 桌面目标机上作为登录服务运行过，或完成过界面实机验收”。

宿主是 Ubuntu 26.04；直接配置缺少 `eclipse-paho-mqtt-c` 的 CMake 包。本轮验证按项目约定使用 `teleop-dev:24.04` 容器完成。

### 1.2 工作区与分支状态

- 当前分支：`dev/ui`，HEAD 为 `346edbf`（2026-12-21，`Add frontend dashboard and message viewer`）。
- `origin/dev/ui` 仍指向 `1246713`（M3a 提交），本地领先 1 个提交；`main` 指向 `c197e60`，`dev/ui` 比 `main` 多 9 个提交。最新提交未推送，整个分支尚未通过 PR 合并。
- 旧快照中“M3a 代码改动尚未提交”已不成立：M3a 已在 `1246713`，本次新增的是前端仪表盘/消息窗增量 `346edbf`。
- 工作区未提交项：
  - 已修改：[coderabbit-pr2-fixes.md](coderabbit-pr2-fixes.md)（格式改动）
  - 未跟踪：[video-stream-format.md](video-stream-format.md)、[rmcs-runtime-verification-plan.md](rmcs-runtime-verification-plan.md)、[install-host-env.sh](../install-host-env.sh)、[docker/net-check.sh](../docker/net-check.sh)
- [video-stream-format.md](video-stream-format.md) 是 2026-12-21 新增的图传协议调研文档，不属于实现代码，尚未入库，也未被 README/施工计划引用。

这些未提交文件不属于最新前端增量的实现代码，不应混入该增量的逻辑判断。

---

## 2. 从代码确认已经实现的功能

### 2.1 协议与 IPC

| 区域 | 实现 |
|---|---|
| 官方 topic 层 | [topics.inc](../proto/topics.inc) 是 32 个 topic 的唯一真源；上行 1–9、下行 10–32；7 条指令标记为 UI 可发；[rm_proto](../libs/rm_proto/include/rm_proto/codec.hpp) 提供编解码。 |
| 协议整理 | [custom-terminal-protocol.md](custom-terminal-protocol.md) 与 `proto/rm/terminal.proto` 覆盖 32 条官方消息；`KeyboardMouseControl` 只留协议位，v1 不产生。 |
| IPC 库 | [teleop_ipc](../libs/teleop_ipc/README.md) 为自包含 header-only 库：32 B 大端帧头、SEQPACKET、session/握手、seq、peercred、手写 IPC codec。 |
| IPC 客户端 | [ipc_client.hpp](../src/ipc/ipc_client.hpp)：重连退避、握手超时、版本/peercred 分类、上行单槽、下行有界队列、健康超时、计数。 |
| IPC 探针 | [ipc_probe](../tools/ipc_probe/main.cpp)：可做无桥自测、75/50 Hz 握手、延迟记录、RTT。 |

### 2.2 通信进程 `teleop-node`

| 能力 | 实现 |
|---|---|
| 主循环与生命周期 | [node.hpp](../src/node/node.hpp)：epoll + signalfd；SIGTERM 优雅退出；无 RMCS 时保持连接尝试、MQTT/录制/UI 照常运行。 |
| MQTT | [mqtt_client.hpp](../src/mqtt/mqtt_client.hpp)：Paho 单连接、23 路订阅、逐主题重订阅、QoS 0/1、clientID 运行期重建、句柄后台退役与重连门控。 |
| 上行分发 | [upstream_queue.hpp](../src/mqtt/upstream_queue.hpp)：7 条指令有界 FIFO + 限速；MapClick 独立 500 ms 间隔；断连时清空待发命令。 |
| 录制 | [recorder.hpp](../src/record/recorder.hpp)：数据写 `mqtt_up.pb.zst` / `mqtt_down.pb.zst`，manifest、marker、gaps、计数器、周期 flush、尾部截断容忍读取。 |
| 展示服务端 | [ui_server.hpp](../src/uilink/ui_server.hpp)：单 UI、Hello/Ack、32 通道表、23 路下行单槽、1 Hz Health、RecordState、7 条指令 ACK、可靠控制队列、clientID 修改流程。 |
| 配置/日志 | [config.hpp](../src/core/config.hpp)：TOML 配置；[log.hpp](../src/core/log.hpp)：异步 `[时间][级别][模块]` 格式；支持 `--socket`、`--ui-socket`、`--record-mode` 等命令行开关。 |
| 进程服务化 | [teleop-node.service](../packaging/systemd/teleop-node.service)：`Restart=always`、`RestartSec=0.2`、`KillSignal=SIGTERM`、`WantedBy=default.target`。**unit 存在，目标机实际 enable/stop/restart 未验收。** |

### 2.3 模拟器与工具

- `teleop-sim`：75 Hz `UpData`、1 Hz Health、下行接收、断连/慢读/停发注入。
- `referee-sim`：Paho MQTT，23 路下行、8 路上行解码计数、`--check-rates`。
- `record-dump`：录制文件计数/时间范围检查；`plot_latency.py`：延迟图表。
- [sim-demo.sh](../scripts/sim-demo.sh)：broker + 两个模拟器 + node；支持 `--dry-run` 和录制断言。
- `gui-smoke`：Qt Quick 环境验证；不是业务前端。

### 2.4 前端（M3a 壳 + 主仪表盘/消息窗增量）

| 能力 | 实现 |
|---|---|
| UI link 客户端 | [ui_client.hpp](../src/uilink/ui_client.hpp)：握手、协议版本检查、连接退避、23 路最新数据、Health、RecordState、命令 ACK、命令队列；不依赖 Qt。 |
| 数据层 | [telemetry_store.hpp](../src/ui/telemetry_store.hpp)：用 `rm_proto` 解码下行，每个通道保留最新帧；统计解码错误；从 `GameStatus.current_stage == 4` 判断比赛状态。 |
| 主仪表盘 | [dashboard_model.hpp](../src/ui/dashboard_model.hpp)、[app_bridge.hpp](../src/ui/app_bridge.hpp) 与 [main.qml](../src/ui/qml/main.qml)：四个血量环、基地/前哨占领色与呼吸、经济/伤害/累计控制度、双方机器人卡、血量上限（哨兵固定 400、其余优先 `RobotStaticStatus`，否则观察上限）、本机弹药、Buff 与过期裁剪；按 [前端界面设计](teleop-client-ui-design.md) v0.1 落地。 |
| 消息小窗 | [message_formatter.hpp](../src/ui/message_formatter.hpp) 覆盖 23 路下行消息；[MessagesWindow.qml](../src/ui/qml/MessagesWindow.qml) 列出 23 个 topic、显示选中 topic 的最新一帧解码字段；复用已有展示链路，不新增订阅。 |
| ClientID 切换 | [SettingsWindow.qml](../src/ui/qml/SettingsWindow.qml)：仅允许 8 个值，提交后显示等待/成功/失败状态；主界面以节点确认生效后的 `client_id` 为准切换视角和配色。 |
| QML 组件 | [HealthRing.qml](../src/ui/qml/HealthRing.qml)、[RobotCard.qml](../src/ui/qml/RobotCard.qml)、[BuffIcon.qml](../src/ui/qml/BuffIcon.qml) 等已加入；`main.qml` 默认 1280×720、最小 1024×600。 |
| 辅助窗口/托盘 | [HealthWindow.qml](../src/ui/qml/HealthWindow.qml) 与 [SettingsWindow.qml](../src/ui/qml/SettingsWindow.qml)；[tray_controller.hpp](../src/app/tray_controller.hpp)：面板、状态、通信进程、设置、退出；关闭主窗隐藏到托盘；托盘不可用时显示 3 秒提示。 |
| 单实例 | [single_instance.hpp](../src/app/single_instance.hpp)：`flock` + 本地 socket；第二次启动会唤回已有窗口。 |
| 进程控制 | [service_controller.hpp](../src/app/service_controller.hpp)：异步 `systemctl --user start/stop/restart`；前端启动时若 UI 未连接则自动拉起 node；退出时先停 node。 |
| 安装 | [install-user.sh](../scripts/install-user.sh)：安装 node/client/QML/图标/desktop/systemd unit/node 配置；可选 `--autostart`；不覆盖已有 `node.toml`。 |
| QML 加载与桌面入口 | 支持 `--ui-dir`；[teleop-client.desktop.in](../packaging/desktop/teleop-client.desktop.in) 与图标资源已提供。 |
| 构建开关 | `TELEOP_BUILD_FRONTEND`：默认 ON；`TELEOP_BUILD_FRONTEND=OFF` 可构建不含 Qt 的 lean 树。 |

**前端当前没有实现或尚未收口的内容**：

- 视频：UDP 3334 收包、重组、HEVC 解码、视频面；当前仍是占位。
- 地图和下方中央预留区：保持布局占位，内容与数据源未定义。
- 旧计划中的前端 7 条指令表单、Qt Charts、主题/`panels.json` 动态编排：均未做；节点已支持的录制启停控制也没有 QML 按钮。其中 7 条指令/Qt Charts 与新 UI 设计的范围存在冲突，见 §5.3。
- 24.04 目标机上的 systemd、托盘、主界面/消息窗实机验收尚未执行。
- 音频是 v1 非目标。

### 2.5 图传协议调研（M0 前置，未入库）

| 项 | 现状 |
|---|---|
| 文档 | [video-stream-format.md](video-stream-format.md) v0.1（2026-12-21）；从 `RM26_Client` 的接收/解码链路反推，不是官方协议原文。 |
| 内容 | 补齐 UDP 3334 的 8 字节大端头、分片按 `frag_index` 重组、`frame_bytes` 校验、HEVC Annex-B 访问单元、NAL 类型、参数集传递与访问单元边界；并提出比参考实现更严格的完整性校验。 |
| 代码 | **没有**。没有 `src/video`、UDP 收包/重组器、解码管线、假 3334 发送端或测试。 |
| 状态 | 文档未跟踪、未被 README/施工计划引用；不能把这份调研当作 M0 已实现或已验收。 |

### 2.6 外部终端桥

客户端仓库本身不包含 `rmcs_terminal_bridge`。现有跨仓进展来自桥仓和联调记录：

- Link / 组件 / launch 级联调已通过；客户端 60 B/600 s 不绑核 IPC 延迟基线已完成。
- 2026-12-12 的 `rmcs-runtime` 预演覆盖 V0–V3 测试组件路径；V4 故障、V5 runtime 600 s、V7 部署未完成。
- 生产 `ControlSource`（上行 producer + 下行 consumer）和 operator YAML 尚未完成，V6 被阻塞；桥仓 D5 仍为挂起。
- 因此 **I0 runtime 不能因测试组件预演通过而视为完成**。

---

## 3. 对照施工计划：进度位置

### 3.1 施工计划批次

| 批次 | 状态 | 依据 |
|---|---|---|
| B0 骨架、B1 协议层、B5a 容器、B2 IPC、B2b 客户端 IPC | ✅ 完成 | 代码、测试与既有验收记录都在；当前构建仍通过 |
| B3 模拟器 | ✅ 完成 | `teleop_sim`、`referee_sim`、`sim-demo.sh` 可运行 |
| B4a/B4b 通信进程与 UI link | ✅ 完成 | node/MQTT/录制/UI server/7 条指令/clientID 已实现；systemd 实机停启仍待目标机 |
| B5b 前端开发环境 | ✅ 完成 | 24.04 dev 镜像的 Qt/GStreamer/软件 GUI 已验收 |
| I0 两端联调 | ⏸ 挂起 | Link/组件/launch 和 Link 600 s 基线已过；runtime 因 RMCS 生产侧未完成而挂起 |
| M3a 前端壳与运行形态 | 🟡 代码完成，待目标机验收 | F0/F1 代码与本地测试已完成；24.04 systemd/托盘实机验收待执行 |
| M3 前端先行增量（`346edbf`，计划未登记） | 🟡 代码完成，待实机验收；未写入计划 | 主仪表盘、23 路消息窗、ClientID 切换已实现；新增 3 个仪表盘/格式化用例；本地 25/25 通过 |
| M0 图传 spike | ⬜ 代码未开始 | 只有未入库的协议反推文档；没有收包、重组、解码或发送端代码 |

> 施工计划仍是 v1.22（2026-12-15）：没有记录 `346edbf`，仍写 M3a “不做 clientID 编辑”、测试 24/24，并把下一阶段写成 M0。计划第 9 节和后续 M0 批次定义都需要补；本表按代码、测试与提交判断。

### 3.2 对照架构里程碑

| 里程碑 | 当前实现 |
|---|---|
| M0 环境验证 / 图传 spike | ❌ 代码未开始；只有未入库的图传协议调研；当前开发机无 `/dev/dri` |
| M1 控制链路 | 主体已通过；runtime 慢消费者验收仍随 I0 挂起 |
| M2 通信进程 | 功能主体完成；`RMCS 产出 → publish p99 < 2 ms` 没有实测记录，现有 0.282 ms 是 IPC probe 延迟，不是 MQTT publish |
| M3 前端 | 🟡 M3a 壳与主仪表盘/消息窗已实现；视频、地图、中央预留区、7 条指令/Qt Charts/主题等未完成或待范围收口 |
| M4 回放与发布 | 🟡 数据录制/会话目录已有；视频录制、ReplaySource、样例会话、AppImage、deb 未做 |

---

## 4. 距离完整 v1 还差什么

| 缺口 | 具体内容 | 现状 |
|---|---|---|
| M0 图传验证 | 假 UDP 3334 发送器、重组器、60 fps 完整帧、软件/硬件解码耗时、`qml6glsink` vs `appsink + FBO` 路线确认 | 未开始；仅有协议反推文档 |
| 完整前端 | 视频、地图、中央预留区；旧计划的 7 条指令、Qt Charts、主题/`panels.json` 收口 | 主仪表盘/消息窗已完成；其余未做或范围未定 |
| 前端命令 | 7 条指令的 UI 表单与交互、录制启停按钮 | UI link 客户端 API 已有；QML 目前只接了 ClientID，未接这些；7 条指令在新 UI 设计中的范围待确认 |
| 界面未决项 | 图传/地图/中央预留区数据源、敌方经济和弹药、低血量阈值、占领优先级、Buff 图标/排布、呼吸参数、断链后是否保留旧值、窗口缩放、消息历史/设置其余项 | 见 [前端界面设计](teleop-client-ui-design.md) §9；尚未收口 |
| 视频录制 | `video/seg_*.mkv`、`segments.jsonl`、分段、IDR 等待、leaky queue | 未开始 |
| 回放 | `DataSource` / `LiveSource` / `ReplaySource`、虚拟时钟、LIVE/REPLAY 状态、回放禁用指令、样例会话 | 未开始 |
| 录制运维 | 按容量/时长的滚动保留、健康度采样写 manifest 或独立文件 | 未实现 |
| 目标机运行验收 | M3a systemd enable/stop/restart、`kill -9` 重启、登录自启；托盘、主仪表盘、消息窗和 ClientID 切换的 24.04 实机验收；runtime V4–V7 | 未执行 |
| 性能与长稳 | publish p99 < 2 ms、慢消费者、30 min 无 RMCS、24 h soak、`kill -9` 前端 20 次 | 未执行 |
| 单实例 | 节点进程的 `flock` 单实例（架构 R2） | 未实现；前端已实现 |
| 打包发布 | AppImage（可选 deb）、`SHA256SUMS`、tag 触发 Release、样例会话 | 未开始 |
| CI 完整要求 | GCC/Clang 双编译器、ASan/UBSan/TSan、fuzz、`reuse lint`、镜像 digest 固定、tag Release | 当前只有基础 CI + frontend job；最新提交尚未产生 CI 结果 |
| 跨仓生产集成 | 生产 `ControlSource`、下游 `CustomByteBlock` consumer、operator YAML、`/rmcs_install`、桥仓 D3 CI | D5 / I0 挂起 |
| 构建/脚本小项 | `scripts/fmt.sh` 仍不存在；`tests/fuzz`、`docker-compose.yml` 等尚未完成 | 未做 |

v1 明确不做：3D 地图、键鼠输入、多客户端、音频、云端。这些不计入缺口。

---

## 5. 挂起、待验收与范围冲突

### 5.1 唯一明确挂起：I0 runtime / 桥 D5

挂起原因：

- RMCS 侧生产 `ControlSource` 的上行 producer 与下行 consumer 未完成；
- operator YAML 尚未加入终端桥；
- `/rmcs_install` 默认内容未固化；
- runtime 的 V4 故障、V5 600 s、V7 部署重启未完成，V6 生产作者组件被阻塞。

测试组件预演不能当作 D5 完成。客户端侧 [runtime 验收方案](rmcs-runtime-verification-plan.md) 也把 V6 记为挂起；但该文件当前未纳入版本控制。

### 5.2 待验收/待执行，不等同于挂起

- **M3a 24.04 目标机**：`install-user.sh`、systemd enable/restart、登录自启、`kill -9` 自动拉起、GNOME Wayland 托盘、托盘菜单与退出流程。
- **最新前端增量 24.04 实机**：主仪表盘、消息窗、ClientID 切换在真实目标机上的显示与交互；当前 QML 由 `ui_smoke` 加载、模型由单元测试覆盖，不能替代实机验收。
- **node 的 systemd 实机停启**：unit 文件存在，仍未在目标机执行。
- **桥仓 D3 CI**：独立待办，不是 D5 挂起的一部分。
- **录制滚动保留、健康度落盘**：明确未进入现有 M3a 范围。
- **GitHub Actions**：workflow 存在；`346edbf` 尚未推送，没有对应 CI 结果；本地容器测试不能替代一次真实 GitHub Actions 运行。
- **图传协议调研文档**：[video-stream-format.md](video-stream-format.md) 未跟踪、未被引用；需评审后决定是否入库。

### 5.3 范围与文档冲突（需收口）

- **前端是否还提供 7 条指令入口**：架构 M3 和施工计划 M3 仍要求 7 条指令；新 [前端界面设计](teleop-client-ui-design.md) §8 把界面定为只读监控，除 ClientID 外不要求前端向外部发送指令，主界面也没有相关入口。
- **ClientID 编辑是否仍属于 M3a 不做项**：施工计划 M3a 的“不做”仍列 ClientID 编辑，但代码和同一次提交的 UI 设计已经实现。
- **旧计划的完整遥测面板/Qt Charts 与新主界面的关系**：新设计以主仪表盘 + 23 路消息小窗呈现数据，没有列出图表要求；旧计划仍把 Qt Charts 写成未做项，需要明确保留还是删除。
- **UI 设计自身的 9 项未决**：低血量阈值、Buff 图标与排布、断链保留旧值、窗口适配、消息历史等，详见 [前端界面设计](teleop-client-ui-design.md) §9。

---

## 6. 文档时效性与本轮跟进

| 文档 | 当时状态 |
|---|---|
| [README.md](../README.md) | 仍写 M3a 与 `ctest` 24/24，只新增了前端界面设计的链接；没有反映仪表盘、消息窗、ClientID 编辑和 `346edbf` |
| [施工计划](teleop-client-implementation-plan.md) | v1.22（2026-12-15），未记录 `346edbf`；仍写 M3a 不做 ClientID 编辑、24/24、下一阶段 M0；尚未展开 M0 批次定义 |
| [开发容器文档](teleop-client-dev-environment.md) | v0.6（2026-12-15），仍写 24/24 与 M3a 前端 CI；容器基线本身仍有效，未反映最新前端增量 |
| [架构文档](teleop-client-architecture.md) | v1.14（2026-12-04），仍为设计基准；M3 的“7 条指令”与新版 UI 设计的只读范围需要对齐 |
| [runtime 验收方案](rmcs-runtime-verification-plan.md) | 最新记录；文件当前未入库，README/计划中的链接在已提交树中会断 |
| [ipc-protocol.md](ipc-protocol.md) | 与桥仓副本正文一致（正文指纹 `9e6223a3…`）；头部 v1.1 与表内 v1.0 的版本元数据仍不一致，“展示链路 body schema 实现前另定”的表述已过时 |
| [B5b 验收记录](b5b-acceptance.md) | 记录的是当时 20/20；当前已到 25/25 |
| [延迟测试报告](latency-test-report.md) | 仍有效；口径只到桥 executor → probe，不含 MQTT publish |
| [前端界面设计](teleop-client-ui-design.md) | v0.1（2026-12-20），已入库并由 README 链接；主界面/消息窗主体已落地，§9 仍有 9 项未决 |
| [video-stream-format.md](video-stream-format.md) | v0.1（2026-12-21）；仅协议调研，未入库、未被引用，不能代表 M0 实现 |
| 桥仓 `docs/design.md` | v1.2（2026-11-22），仍写 D5 未回填 2026-12-12 的测试组件预演；D3 CI 待做 |

> 本轮只更新本文。README、施工计划、开发容器文档中的 `24/24`、M3a 范围和“下一阶段 M0”口径尚未同步，仍需按项目约定补施工计划第 9 节并同步相关文档。

> 本文不修改 R2 结论：如果某项只写在计划或文档里、代码里没有对应实现，本文按“未实现”处理。

---

## 7. 下一步

1. **先补计划与范围口径**：更新施工计划第 9 节，登记 `346edbf`；确认 7 条指令前端入口、Qt Charts 等旧计划项是否保留，并同步 README/开发容器文档。
2. **在 24.04 目标机收口 M3a 与前端增量**：执行 `scripts/install-user.sh`，验收 systemd 服务、托盘、登录自启、`kill -9` 拉起、退出与录制 flush；再验收主仪表盘、消息窗、ClientID 切换的实机显示与交互，把结果写入验收记录。
3. **走 PR 合并 `dev/ui`**：推送 `346edbf`，确保 `dev` 与 `ci` 两个 CI 预设通过；M3a 目标机验收仍作为待验收项记录，不能用容器测试代替。
4. **进入 M0 图传 spike**：评审并入库存放 [video-stream-format.md](video-stream-format.md)，实现假 UDP 3334 发送器 + 重组器 + `x265enc` 测试流 + 软件解码耗时；目标 GPU 上再验 `vah265dec`。
5. **M0 后再进入 M3 剩余前端**：视频面、地图/预留区、主题与面板编排、7 条指令/录制控制（若范围确认保留）及其他未决项。
6. **I0 runtime 等外部条件到位后恢复**：生产作者组件、下游消费、operator YAML、`/rmcs_install`、V4–V7。

---

## 8. 更新规则

- 每完成一个施工批次，先更新施工计划第 9 节，再更新本文的“当前最准确结论”、进度位置和缺口表。
- 新增功能以代码和测试为准；本文不得把“文档里写了”当作“已实现”。
- 目标机验收未执行的项目必须保留“待验收”标记，不得因为本地容器测试通过而标为完成。
- 每次更新本文都要核对：HEAD/分支与推送状态、测试总数与预设、工作区未提交项、施工计划/README 的口径是否同步。
- 本文是状态快照；架构和施工标准仍以对应设计文档为准。
