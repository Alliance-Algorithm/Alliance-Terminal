# 项目现状（从实现推断）

> **当前最准确结论（2026-12-15）**  
> 客户端仓库已经完成到 **M3a：通信进程侧 B0–B5b + 最小 `teleop-client` 前端壳/运行形态**。  
> **M3a 的代码和本地测试已完成，但 24.04 目标机上的 systemd 服务与托盘实机验收尚未执行。**  
> **唯一明确挂起的是 I0 runtime / 桥仓 D5**；按施工计划，下一编码批次是 **M0 图传 spike**。  
> 面向完整 v1，仍然缺少整个图传、完整遥测面板、前端录制/指令操作、视频录制、回放、发布打包以及一批长稳与工程化验收。

| 项 | 内容 |
|---|---|
| 文档版本 | v1.0 |
| 基准日期 | 2026-12-15 |
| 代码基准 | `dev/ui` 分支工作区；M3a 改动截至快照时尚未提交 |
| 工作环境 | 当前开发机 Ubuntu 26.04.1 LTS，无 `/dev/dri`；验收目标为 Ubuntu 24.04 |
| 证据优先级 | **代码、测试、构建产物 > 施工计划/架构文档 > README 摘要**；本文就是按前者重新核对的 |
| 不建议把它当作 | 架构决策文档、施工标准或完整的验收记录 |

> 本文是状态快照，不是需求或验收规范。发生冲突时，协议/架构/施工计划决定“应该怎样”，本文决定“根据当前实现看实际到了哪里”。

---

## 0. 一页结论

| 问题 | 结论 |
|---|---|
| 现在在哪一步 | **M3a 代码完成，等待 24.04 目标机验收；下一阶段 M0。** |
| 通信进程侧 | B0–B4b 已完成：协议、IPC、MQTT、录制、UI link server、clientID、录制控制、模拟器、systemd unit 都已落地。 |
| 前端侧 | M3a 最小壳已完成：UI link client、TelemetryStore、QML 窗口、托盘、单实例唤回、进程控制、用户级安装脚本。 |
| 前端完整功能 | **未完成**：没有图传、完整遥测面板、图表、7 条前端指令表单、回放。 |
| 数据/视频录制 | 数据录制已完成；**视频录制未做**；数据录制滚动保留、健康度落盘也未做。 |
| 当前挂起 | **I0 runtime / 桥 D5**，原因仍是 RMCS 生产作者组件和 `CustomByteBlock` 下游消费未完成。 |
| 当前未验收 | M3a 目标机 systemd/托盘、`publish` p99、runtime V4–V7、30 min/24 h 长稳等。 |
| 当前代码状态 | 24.04 dev/ci 容器内 `ctest` 24/24；关闭前端目标时 23/23；GitHub 新增 frontend job 尚未实际运行。 |

---

## 1. 验证基线

### 1.1 本文依据的本地验证

| 验证 | 结果 |
|---|---|
| `ctest --preset dev`（Ubuntu 24.04 dev 容器，含前端） | **24/24 通过** |
| `ctest --preset ci`（Release + `-Werror`，含前端） | **24/24 通过** |
| `TELEOP_BUILD_FRONTEND=OFF` 的构建与测试 | **23/23 通过** |
| `ui_smoke`（offscreen / `QT_QUICK_BACKEND=software`） | 通过；控制台无 QML 警告 |
| 真实 `teleop-node` + `referee-sim` 的 UI link 集成 | 通过；握手、23 路数据、录制启停确认 |
| `dev-shell.sh --gui` 的宿主机演示 | `tray available=true`，`link active ... channels=32` |
| `install-user.sh` 临时 HOME 安装 | 文件与 desktop/unit/QML 安装成功；无系统 systemd 时给出 warning |
| node 二进制依赖检查 | 未链接 Qt/GStreamer |
| 24.04 目标机 systemd / 托盘 | **未执行，待验收** |

当前证明的是“代码在 24.04 开发容器里能构建、能连接、能测试”，**不是**“已在 24.04 桌面目标机上作为登录服务运行过”。

### 1.2 工作区状态

- 当前分支：`dev/ui`，M3a 代码改动尚未提交。
- 本轮之前的四个未提交文件仍保持未入库：
  - [runtime 联调验收方案](rmcs-runtime-verification-plan.md)
  - `install-host-env.sh`
  - `docker/net-check.sh`
  - [PR #2 修复记录](coderabbit-pr2-fixes.md) 的格式改动

这些文件不属于 M3a 的实现代码，不应混入本次逻辑判断。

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

### 2.4 前端壳与运行形态（M3a）

| 能力 | 实现 |
|---|---|
| UI link 客户端 | [ui_client.hpp](../src/uilink/ui_client.hpp)：握手、协议版本检查、连接退避、23 路最新数据、Health、RecordState、命令 ACK、命令队列；不依赖 Qt。 |
| 前端口令工具 | `start_record` / `stop_record` / `publish` / `set_client_id` API 已在客户端实现，但 **QML 壳当前不提供这些按钮或 7 条指令表单**。 |
| 数据层 | [telemetry_store.hpp](../src/ui/telemetry_store.hpp)：用 `rm_proto` 解码下行，每个通道保留最新帧；统计解码错误；从 `GameStatus.current_stage == 4` 判断比赛状态。 |
| QML 主壳 | [main.qml](../src/ui/qml/main.qml)：LINK/IPC/MQTT/REC 状态、Health 面板、已收通道计数、VIDEO 占位；无完整遥测面板、无图传。 |
| 辅助窗口 | [HealthWindow.qml](../src/ui/qml/HealthWindow.qml) 与 [SettingsWindow.qml](../src/ui/qml/SettingsWindow.qml)：健康度小窗和只读配置信息。 |
| 托盘 | [tray_controller.hpp](../src/app/tray_controller.hpp)：`QSystemTrayIcon` 菜单：面板、状态、通信进程、设置、退出；关闭主窗隐藏到托盘；托盘不可用时显示 3 秒提示。 |
| 单实例 | [single_instance.hpp](../src/app/single_instance.hpp)：`flock` + 本地 socket；第二次启动会唤回已有窗口。 |
| 进程控制 | [service_controller.hpp](../src/app/service_controller.hpp)：异步 `systemctl --user start/stop/restart`；前端启动时若 UI 未连接则自动拉起 node；退出时先停 node。 |
| 安装 | [install-user.sh](../scripts/install-user.sh)：安装 node/client/QML/图标/desktop/systemd unit/node 配置；可选 `--autostart`；不覆盖已有 `node.toml`。 |
| QML 加载与桌面入口 | 支持 `--ui-dir`；[teleop-client.desktop.in](../packaging/desktop/teleop-client.desktop.in) 与图标资源已提供。 |
| 构建开关 | `TELEOP_BUILD_FRONTEND`：默认 ON；`TELEOP_BUILD_FRONTEND=OFF` 可构建不含 Qt 的 lean 树。 |

**M3a 当前没有实现的内容**：视频、完整面板、Qt Charts、7 条指令表单、clientID 编辑、主题 JSON/`panels.json` 动态编排、托盘图标的 24.04 实机验证、systemd 服务实机验证。音频是 v1 非目标。

### 2.5 外部终端桥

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
| M3a 前端壳与运行形态 | 🟡 代码完成，待目标机验收 | F0/F1 代码和本地 24 项测试已完成；24.04 systemd/托盘实机验收待执行 |
| M0 图传 spike | ⬜ 下一阶段 | 没有图传收包、重组器或 H.265 解码实现 |

> 施工计划 v1.22 的状态写作：M3a 代码完成、待 24.04 目标机验收；I0 runtime 挂起；下一阶段 M0。

### 3.2 对照架构里程碑

| 里程碑 | 当前实现 |
|---|---|
| M0 环境验证 / 图传 spike | ❌ 未开始；当前开发机无 `/dev/dri` |
| M1 控制链路 | 主体已通过；runtime 慢消费者验收仍随 I0 挂起 |
| M2 通信进程 | 功能主体完成；`RMCS 产出 → publish p99 < 2 ms` 没有实测记录，现有 0.282 ms 是 IPC probe 延迟，不是 MQTT publish |
| M3 前端 | 🟡 仅前端壳和 UI link 客户端完成；图传、完整面板、图表、7 条指令 UI、完整体验未做 |
| M4 回放与发布 | 🟡 数据录制/会话目录已有；视频录制、ReplaySource、样例会话、AppImage、deb 未做 |

---

## 4. 距离完整 v1 还差什么

| 缺口 | 具体内容 | 现状 |
|---|---|---|
| M0 图传验证 | 假 UDP 3334 发送器、重组器、60 fps 完整帧、软件/硬件解码耗时、`qml6glsink` vs `appsink + FBO` 路线确认 | 未开始 |
| 完整前端 | 视频管线、视频面、完整遥测面板、Qt Charts、主题/`panels.json`、设置中的业务项 | 未开始 |
| 前端命令 | 7 条指令的 UI 表单与交互、录制启停按钮、clientID 编辑 | UI link 客户端 API 已有，QML 未接 |
| 视频录制 | `video/seg_*.mkv`、`segments.jsonl`、分段、IDR 等待、leaky queue | 未开始 |
| 回放 | `DataSource` / `LiveSource` / `ReplaySource`、虚拟时钟、LIVE/REPLAY 状态、回放禁用指令、样例会话 | 未开始 |
| 录制运维 | 按容量/时长的滚动保留、健康度采样写 manifest 或独立文件 | 未实现 |
| node 运行验收 | 目标机 systemd enable/stop/restart、`kill -9` 重启、登录自启、runtime V4–V7 | 未执行 |
| 性能与长稳 | publish p99 < 2 ms、慢消费者、30 min 无 RMCS、24 h soak、`kill -9` 前端 20 次 | 未执行 |
| 单实例 | 节点进程的 `flock` 单实例（架构 R2） | 未实现；前端已实现 |
| 打包发布 | AppImage（可选 deb）、`SHA256SUMS`、tag 触发 Release、样例会话 | 未开始 |
| CI 完整要求 | GCC/Clang 双编译器、ASan/UBSan/TSan、fuzz、`reuse lint`、镜像 digest 固定、tag Release | 当前只有基础 CI + frontend job |
| 跨仓生产集成 | 生产 `ControlSource`、下游 `CustomByteBlock` consumer、operator YAML、`/rmcs_install`、桥仓 D3 CI | D5 / I0 挂起 |
| 构建/脚本小项 | `scripts/fmt.sh` 仍不存在；`tests/fuzz`、`docker-compose.yml` 等尚未完成 | 未做 |

v1 明确不做：3D 地图、键鼠输入、多客户端、音频、云端。这些不计入缺口。

---

## 5. 挂起与待验收

### 5.1 唯一明确挂起：I0 runtime / 桥 D5

挂起原因：

- RMCS 侧生产 `ControlSource` 的上行 producer 与下行 consumer 未完成；
- operator YAML 尚未加入终端桥；
- `/rmcs_install` 默认内容未固化；
- runtime 的 V4 故障、V5 600 s、V7 部署重启未完成，V6 生产作者组件被阻塞。

测试组件预演不能当作 D5 完成。客户端侧 [runtime 验收方案](rmcs-runtime-verification-plan.md) 也把 V6 记为挂起；但该文件当前未纳入版本控制。

### 5.2 待验收/待执行，不等同于挂起

- **M3a 24.04 目标机**：`install-user.sh`、systemd enable/restart、登录自启、`kill -9` 自动拉起、GNOME Wayland 托盘、托盘菜单与退出流程。
- **node 的 systemd 实机停启**：unit 文件存在，仍未在目标机执行。
- **桥仓 D3 CI**：独立待办，不是 D5 挂起的一部分。
- **录制滚动保留、健康度落盘**：明确未进入现有 M3a 范围。
- **GitHub frontend job**：workflow 已改，但本次本地验证不能替代一次真实 GitHub Actions 运行。

---

## 6. 文档时效性与本轮跟进

| 文档 | 当时状态 |
|---|---|
| [README.md](../README.md) | 已更新 M3a 进度、用户级安装与当前验证口径 |
| [施工计划](teleop-client-implementation-plan.md) | v1.22，已记录 M3a 代码完成/目标机验收待执行；下一阶段 M0 |
| [开发容器文档](teleop-client-dev-environment.md) | 已更新 M3a 前端 CI 作业、Qt 运行环境和 §2.3/§9 的旧版本引用 |
| [架构文档](teleop-client-architecture.md) | 仍为设计基准；里程碑表不是进度表 |
| [runtime 验收方案](rmcs-runtime-verification-plan.md) | 最新记录；文件当前未入库，README/计划中的链接在已提交树中会断 |
| [ipc-protocol.md](ipc-protocol.md) | 与桥仓副本正文指纹一致；头部 v1.1 与表内 v1.0/变更记录存在版本元数据不一致，展示链路 body schema 的“实现前另定”表述已过时 |
| [B5b 验收记录](b5b-acceptance.md) | 记录的是当时 20/20；当前 dev 测试已是 24/24 |
| [延迟测试报告](latency-test-report.md) | 仍有效；口径只到桥 executor → probe，不含 MQTT publish |
| 桥仓 `docs/design.md` | 仍写 D5 未回填 2026-12-12 的测试组件预演；D3 CI 待做 |

> 本文不修改 R2 结论：如果某项只写在计划或文档里、代码里没有对应实现，本文按“未实现”处理。

---

## 7. 下一步

1. **在 24.04 目标机收口 M3a**：执行 `scripts/install-user.sh`，验收 systemd 服务、托盘、登录自启、`kill -9` 拉起、退出与录制 flush；把验收结果写入验收记录。
2. **提交/合并 `dev/ui`**：M3a 代码尚未 commit，需按项目约定通过 PR 合并；四个既有未提交文件继续不入库。
3. **进入 M0 图传 spike**：假 UDP 3334 发送器 + 重组器 + `x265enc` 测试流 + 软件解码耗时；目标 GPU 上再验 `vah265dec`。
4. **M0 后再进入 M3 完整前端**：视频面、完整遥测面板、7 条指令 UI、主题与面板编排。
5. **I0 runtime 等外部条件到位后恢复**：生产作者组件、下游消费、operator YAML、`/rmcs_install`、V4–V7。

---

## 8. 更新规则

- 每完成一个施工批次，先更新施工计划第 9 节，再更新本文的“当前最准确结论”、进度位置和缺口表。
- 新增功能以代码和测试为准；本文不得把“文档里写了”当作“已实现”。
- 目标机验收未执行的项目必须保留“待验收”标记，不得因为本地容器测试通过而标为完成。
- 本文是状态快照；架构和施工标准仍以对应设计文档为准。
