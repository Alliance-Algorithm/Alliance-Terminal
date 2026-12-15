# 遥控客户端 · 施工计划

| 项 | 内容 |
|---|---|
| 文档版本 | v1.22 |
| 状态 | **施工中**（B0、B1、B5a、B2、B2b、B3、**B4a、B4b**、**B5b 前端开发环境**、**M3a 前端壳与运行形态** 代码完成；M3a 的 24.04 目标机 systemd/托盘验收待执行；I0 Link/组件/launch 和 600 s 基线已通过，**runtime 因外部依赖挂起**；下一阶段 M0） |
| 日期 | 2026-12-15 |
| 关联文档 | `teleop-client-architecture.md`（v1.14）、`custom-terminal-protocol.md`、`teleop-client-dev-environment.md`（v0.6）、`ipc-protocol.md`（v1.1）、`logging.md`、[B5b 验收记录](b5b-acceptance.md)、[runtime 联调验收方案](rmcs-runtime-verification-plan.md)、[项目现状（代码推断）](project-status.md) |

> 本文是"**怎么建**"的施工图：顺序、目录、批次、验收标准。
> "**为什么这么设计**"在架构文档里，本文不重复。
> 规则：**每批做完更新第 9 节，再进入下一批**；改动批次划分要写进第 10 节。

---

## 0. 一页结论

| 项 | 结论 |
|---|---|
| 施工顺序 | **先把 IPC 两端闭环，再做其余**：协议层 → IPC 库 → 客户端 IPC 策略 + 终端桥 → 两端联调 → 模拟器 → 通信进程的 MQTT/录制/UI；Qt 与视频放到 M0/M3 |
| 批次 | **B0 ~ B5 + B2b + I0 + M3a**；桥仓 D0–D5 是外部并行批次 |
| 工期估算 | B0 0.5、B1 1.5、B5a 0.5、B2 1.5、B2b 1.5、I0 0.5–1、B3 1、B4 2.5（B4a/B4b 已完成）、B5b 0.5（已完成）、M3a 3–4（F0/F1，代码完成）（客户端合计 9–11 天；桥仓约 3 天，并行） |
| 优先目标 | **先**让 `ipc_probe` ↔ 终端桥跑通 75/50 Hz、重连、故障注入；**再**用模拟器跑通 MQTT 端到端并落出 `mqtt_up.pb.zst` / `mqtt_down.pb.zst` |
| v1 明确不做 | 3D 地图、键鼠输入、多客户端、音频、云端 |

---

## 1. 施工顺序与依赖

```
B0 骨架
  └─► B1 协议层（proto + topic 表 + 编解码库）
        ├─► B5a 构建/测试容器（Dockerfile + dev-shell + CI 骨架）
        │     └─► B2 teleop_ipc（自包含库）
        │           ├─► B2b 客户端 IPC（core 最小集 + ipc_client + ipc_probe）
        │           │        └─► I0 两端联调（客户端 ↔ 终端桥）
        │           └─► 桥仓 D0–D5（外部，vendor snapshot）
        │                    └─► I0（与 B2b 汇合）
        │                          └─► B3 两个模拟器 ──► B4 通信进程（MQTT/录制/UI）
        │                                                  └─► B5b 前端开发环境 ──► M3a 前端壳/运行形态 ──► M0 视频 spike ──► M3 前端
        └─► （B3 的 MQTT 侧也可以只依赖 rm_proto，但 IPC 两端优先）
```

> **当前优先**：B4a/B4b、B5b、M3a 前端壳/运行形态代码已完成（node/MQTT/录制/uilink/UI 指令/clientID + 26.04 前端开发容器 + 最小前端壳/托盘/systemd 安装）；M3a 的 24.04 目标机 systemd/托盘验收待执行。I0 的 Link/组件/launch 级已通过，`rmcs-runtime` 运行时仍挂起；下一阶段 M0 视频 spike。桥仓不是本计划的批次，D0–D5 见桥仓 `docs/design.md`。
>
> **验收记录**：B5b 的实际执行步骤与结果见 [B5b 前端开发环境验收记录](b5b-acceptance.md)；`rmcs-runtime` 联调见 [runtime 联调验收方案](rmcs-runtime-verification-plan.md)。

**硬约束（每批都要守）**：

1. `teleop-node` 的依赖树里不出现 Qt / GStreamer（CMake target 依赖天然保证 + CI grep 兜底）；
2. 转发路径不改 payload 字节（`bytes` 原样进原样出）；
3. **客户端不解 payload**：`UpData.payload` / `DownData.payload` 是官方 envelope 的序列化字节，只有终端桥组/解；客户端库不包含 `CustomControl`/`CustomByteBlock` codec；
4. 单槽：`LatestValueRegister` 之外不允许出现无界队列；
5. 每批结束时 `ctest` 必须全绿，且 `cmake --preset release` 能编过。

---

## 2. 目录树

★ = 第一批（B0–B5）会真正写下代码的目录；其余是预留位。

```
Alliance-Terminal/
├─ LICENSE ★                     GPL-3.0-or-later（src/）
├─ LICENSE-APACHE ★              Apache-2.0（proto/ libs/ tools/ 及构建脚本）
├─ REUSE.toml ★                  SPDX 归属表
├─ README.md ★                   双语
├─ CMakeLists.txt ★              顶层，按批次逐步打开子目录
├─ CMakePresets.json ★           dev / release / ci / asan / tsan
├─ .clang-format ★               （与 RMCS 同风格）
├─ .clang-tidy ★
├─ .editorconfig ★
├─ .gitignore ★
├─ proto/ ★                      Apache-2.0，字段唯一真源
│  ├─ rm/terminal.proto          32 条官方消息，package rm.terminal
│  ├─ topics.inc                 32 个 topic 的 X-macro 表
│  ├─ ipc.proto                  Hello / HelloAck / UpData / DownData / Health
│  └─ ui_link.proto              UiHello / UiData / UiCmd / UiHealth / ...
├─ libs/
│  ├─ rm_proto/ ★                Apache-2.0：语义 ↔ 字节（header-only）
│  │  └─ include/rm_proto/{topics,codec}.hpp
│  └─ teleop_ipc/ ★              Apache-2.0：帧头 + SEQPACKET + 握手 + IPC codec（header-only、自包含）
│     └─ include/teleop_ipc/{frame,seqpacket,session,control_link,wire}.hpp
├─ src/
│  ├─ core/ ★                    时钟 / 日志 / 错误 / 配置 / LatestValueRegister / Fd RAII
│  ├─ ipc/ ★                     连终端桥：单槽、健康、重连；framing/session 用 teleop_ipc
│  ├─ mqtt/ ★                    Paho 封装 / 单槽发布 / 指令队列 / 限速
│  ├─ record/ ★                  mqtt_up、mqtt_down 写入器 + manifest
│  ├─ node/ ★                    通信进程 main + epoll 事件循环
│  ├─ uilink/ ★                  展示链路 server 端（node 侧）
│  ├─ app/                       前端 main + 托盘（M3）
│  ├─ ui/                        QML / Theme / panels（M3）
│  ├─ video/                     UDP 收包、重组器、GStreamer 管线（M0/M3）
│  ├─ replay/                    ReplaySource（M4）
│  ├─ geo/                       WGS84 ↔ ECEF ↔ ENU（v1 不做）
│  └─ scene/                     3D 地图（v1 不做）
├─ tools/
│  ├─ ipc_probe/ ★               独立 IPC 探针（无 protobuf；客户端 IPC 端联调用）
│  ├─ teleop_sim/ ★              假终端桥（75 Hz / 50 Hz + 故障注入）
│  └─ referee_sim/ ★             假裁判系统（发 23 条、收 8 条；图传模拟后续）
├─ tests/
│  ├─ unit/ ★
│  ├─ integration/ ★
│  └─ fuzz/                      M1 之后
├─ packaging/
│  ├─ systemd/teleop-node.service ★
│  └─ appimage/                  M4
├─ docker/ ★                     Dockerfile（base/dev/ci）+ dev-shell.sh + compose
├─ scripts/ ★                    sim-demo.sh、fmt.sh
├─ .github/workflows/ci.yml      代码能编之后再配
└─ docs/                         五份文档 + adr/（含 ipc-protocol.md）
```

> 终端桥 `rmcs_terminal_bridge` 是 RMCS 仓里的独立子模块，**不在本树、不列入本计划的批次**；本计划只保证 `teleop_ipc` 是自包含子目录；桥仓 vendor 一份快照，线格式契约见 `docs/ipc-protocol.md`。

---

## 3. 构建拓扑与硬约束

```
rm_proto ────────┬──► teleop_sim
                 ├──► referee_sim
                 └──► teleop_ui（M3）

teleop_ipc ──────┬──► teleop_sim
                 ├──► teleop_node
                 ├──► ipc_probe（经 src/ipc/ipc_client）
                 └──► rmcs_terminal_bridge（外部仓，vendor snapshot）

core ──┬──► ipc ──┬──► teleop_node
       │          └──► ipc_probe
       ├──► mqtt ─────┼──► teleop_node
       ├──► record ───┤
       └──► uilink ───┘

core + uilink + rm_proto ──► teleop_ui（M3，才拉 Qt / GStreamer）
```

| 约束 | 落地方式 |
|---|---|
| 通信进程不依赖 UI 框架 | CMake target 依赖里根本没有 Qt/GStreamer；CI 再 `grep -R "Qt\|gst" src/{core,ipc,mqtt,record,node,uilink}` 兜底 |
| 协议层可被别的项目复用 | `proto/`、`libs/` 用 Apache-2.0，且不依赖 `src/` |
| `teleop_ipc` 可被桥仓消费 | 库自包含：不调 `project()`、不用顶层 target、测试不进库的 CMake；独立 CMake 工程能 `add_subdirectory` |
| 客户端不解析 payload | `libs/teleop_ipc` 不包含 `CustomControl`/`CustomByteBlock` codec；节点只搬 `UpData.payload`/`DownData.payload`；代码评审兜底 |
| 前端不能碰控制链路 | `uilink` 里不存在通往 `ipc` 的调用；代码评审 + 单测断言 |

---

## 4. 技术选择

| # | 选择 | 结论 | 理由 |
|---|---|---|---|
| 1 | proto package | `rm.terminal`（官方 32 条）、`teleop.ipc`、`teleop.ui` | 官方未给包名；只影响命名空间，不影响线格式 |
| 2 | topic 编号 | **上行 1–9、下行 10–32**（按整理稿顺序） | 本地概念，固定后录制/调试/UI 三处一致 |
| 3 | protobuf 代码 | **构建时生成**，不提交生成物 | 避免与 `.proto` 不一致 |
| 4 | 错误类型 | `tl::expected` **vendored 单头文件**（v1.3.1，CC0-1.0） | 容器没有代理时 FetchContent 会卡在 configure；vendor 可离线、可复现 |
| 5 | 第三方库 | protobuf / spdlog / zstd / toml++ / GTest / Paho **全部用发行版包** | 24.04 仓库都有；避免 FetchContent 在无网络/无代理时卡 configure |
| 6 | MQTT | `MQTTAsync`（Paho 1.3.13） | 75 Hz 单槽需要非阻塞发布；Paho 1.3.13 不提供 `TCP_NODELAY`，真实链路 p99 超标时按 §8 逃生口切 `libmosquitto` |
| 7 | 事件循环 | 裸 `epoll` + `eventfd` | 架构 §14.5 |
| 8 | 日志 | spdlog（async，热路径禁日志） | 架构 §14.5 |
| 9 | 代码组织 | **header-only**：一个组件 = 一个 `.hpp`，库做成 `INTERFACE` target；只有 `main.cpp`、测试文件、`protoc` 生成物是 `.cpp` | 便于阅读与跳转；避免声明/实现漂移 |
| 10 | IPC 编解码 | **手写** `control_link.hpp` + `wire.hpp`，不依赖 protobuf；测试用 `ipc.pb` 的字节对照 | RMCS 镜像没有 protobuf 开发包；桥侧无法 `protoc` |
| 11 | 终端桥 | **独立仓** `rmcs_terminal_bridge`（GPL-3.0-only）+ RMCS 子模块；vendor `libs/teleop_ipc` 快照（Apache-2.0，保留来源/许可证） | 桥不属于客户端仓；客户端只保留线格式契约 |
| 12 | 录制格式 | `proto/record.proto` + 16 B 文件头（放在 zstd 流内）+ `u32` 长度分帧 | 文件本身是合法 zstd；M4 回放可复用同一 reader |

---

## 5. 命名与路径约定

| 项 | 约定 |
|---|---|
| 二进制 | `teleop-node`（通信进程）、`teleop-client`（前端）、`ipc-probe`（IPC 联调/故障注入）、`teleop-sim`、`referee-sim` |
| systemd unit | `teleop-node.service`（用户级） |
| socket | `~/.local/state/teleop/run/rmcs/control.sock`、`~/.local/state/teleop/run/ui.sock` |
| 配置 | `~/.config/teleop/node.toml`、`~/.config/teleop/ui.toml` |
| 录制 | `~/.local/share/teleop/sessions/<YYYYMMDD_HHMMSS>/` |
| 日志 | journald（`journalctl --user -u teleop-node`） |
| C++ 命名空间 | `libs/teleop_ipc` 用 **`teleop::link`**（避免与 `ipc.pb.h` 生成的 `teleop::ipc` 同名类型冲突）；`src` 用 `teleop::core` / `teleop::ipc` / `teleop::mqtt` / `teleop::record` / `teleop::uilink`；协议代码 `rm::terminal` |
| IPC 客户端 | `teleop::ipc::IpClient`（生产策略，header-only；内部用 `teleop::link`）；`tools/ipc_probe` 只是可执行外壳；不依赖 protobuf |
| 终端桥 | 包 `rmcs_terminal_bridge`（RMCS 子模块）；组件 `TerminalBridgeRx`（owner）/ `TerminalBridgeTx`（partner）；YAML 实例 `terminal_bridge`；接口 `/terminal/custom_control`、`/terminal/custom_byte_block` |
| 线格式文档 | `docs/ipc-protocol.md`（客户端与桥的共同契约） |
| 提交信息 | **英文**；首行首字母大写、直接用动词说清本轮改了什么（`Add ...` / `Fix ...` / `Update ...` / `Remove ...`），≤ 72 字符；不写 `feat:`/`chore:` 之类前缀；正文用短横线列小点；模板见 `.gitmessage` |
| 代码组织 | **header-only**：组件 = 单个 `.hpp`，不建 `.hpp`/`.cpp` 配对；库用 CMake `INTERFACE` target |
| 提交时机 | **不自动提交**：改动留在工作区，由用户决定何时 commit / push |
| 分支与 PR | **不许直接推 `main`**（受保护）：一律开分支 → 测试全绿 → PR → squash 合并；细则见 `Agent.md` §3.7 |

---

## 6. 批次计划

### B0 骨架（0.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 一个能配置、能提交的空仓库 |
| 交付物 | `LICENSE`、`LICENSE-APACHE`、`REUSE.toml`、`CMakeLists.txt`、`CMakePresets.json`、`.clang-format`、`.clang-tidy`、`.editorconfig`、`.gitignore`、`README.md`、`git init` |
| 出口条件 | `cmake --preset dev` 配置成功；首个提交入仓 |
| 验收 | `cmake --preset dev && cmake --preset release` 均无报错；`git log --oneline` 有一条 |

### B1 协议层（1.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 32 条消息可编解码，topic 表唯一 |
| 交付物 | `proto/rm/terminal.proto`、`proto/topics.inc`、`proto/ipc.proto`、`proto/ui_link.proto`、`libs/rm_proto/**`、`tests/unit/test_topics.cpp`、`tests/unit/test_codec.cpp` |
| 出口条件 | `ctest` 绿：32 条齐全、id 唯一、名字唯一、方向/QoS 正确；7 条指令编码字节正确；23 条 decode 回环 |
| 验收 | `ctest -R topics` 与 `ctest -R codec` 全绿 |

### B5a 构建/测试容器（0.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 所有编译与测试都在 Ubuntu 24.04 容器里跑，换台机器结果一致 |
| 交付物 | `docker/Dockerfile`（base/dev/ci 三阶段）、`docker/build.sh`、`docker/dev-shell.sh`、`docker/mosquitto.conf`、`.devcontainer/devcontainer.json`、`.github/workflows/ci.yml` |
| 出口条件 | `./docker/build.sh dev` 成功；容器内 `cmake --preset ci && ctest` 全绿；`build/` 属主是宿主用户 |
| 验收 | `./docker/dev-shell.sh -- bash -lc 'cmake --preset ci && cmake --build --preset ci -j$(nproc) && ctest --preset ci'` |

### B2 IPC 层（1.5 天）

| 项 | 内容 |
|---|---|
| 目标 | `teleop_ipc` 成为**自包含**的 Apache-2.0 header-only 库：帧头、SEQPACKET、session、控制链路 IPC codec；节点/模拟器/终端桥都能消费 |
| 交付物 | `libs/teleop_ipc/**`（`frame`/`seqpacket`/`session`/`control_link`/`wire` + `third_party/tl/expected.hpp`）、`tests/unit/{test_frame,test_seqpacket,test_session,test_control_link,test_ipc_headers}.cpp`、`docs/ipc-protocol.md` |
| 出口条件 | 32 字节帧头 **golden bytes**（大端）往返正确；截断/超长/`body_len` 不符被拒；抽象/路径 socket 上发一帧收一帧；握手/seq/session 状态正确；手写 IPC codec 与 `ipc.pb` 逐字节一致；`payload` 0/60/300/1400 B 原样往返；库能在**独立 CMake 工程**里 `add_subdirectory` 后编过一个最小 TU |
| 验收 | 五个测试全绿（命令见下）；容器内 `dev`、`ci`（`-Werror`）全绿 |

> 本批**不实现**终端桥；桥的 Rx/Tx 组件、官方 envelope codec、rmcs-runtime 部署属于桥仓自己的计划（见桥仓 `docs/design.md`）。
>
> `docs/ipc-protocol.md` 是与桥仓共用的文档：两边各一份、内容一致；修改时必须同时改对端（见 `Agent.md` §3.8）。

```bash
ctest -R 'frame|seqpacket|session|control_link|ipc_headers'
```

### B2b 客户端 IPC 策略（1.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 客户端 IPC 端成为**可运行的进程**：连接/退避、握手、上行单槽、健康、下行发送、计数；不碰 MQTT/录制/UI |
| 交付物 | `src/core/{clock,error,latest_value_register}.hpp`（最小集，不拉 spdlog/toml）、`src/ipc/ipc_client.hpp`、`tools/ipc_probe/**`（独立可执行，**不依赖 protobuf**）、`tests/unit/{test_core,test_ipc_client}.cpp` |
| 出口条件 | `ipc-probe` 能连上对端（真桥；单测用 socketpair）：握手成功；收 75 Hz `UP_DATA`、发 50 Hz `DOWN_DATA`；`EAGAIN` 丢帧计数；断线退避重连；健康超时；上行单槽覆盖计数正确；`payload` 只搬不解析；**无桥时** `ipc-probe --duration` 正常跑完（连接尝试/退避/最后错误），不崩溃、不阻塞 |
| 验收 | `ctest -R ipc_client` 全绿；`ipc-probe --socket … --duration 10 --down-hz 50 --stats` 打印握手/速率/计数 |

> `ipc_client` 是生产策略，不是探针专用；B4 的 `teleop-node` 直接复用它，`ipc_probe` 只是可执行外壳 + 故障注入。
>
> `ipc_probe` 是机器人/MQTT 侧的**测试替身**：上行只计数 `UpData.payload`，下行发硬编码的官方 `CustomByteBlock` 样例；它不进入生产路径，也不改变“客户端不解 payload”的约束。
>
> **无 RMCS 模式**：`IpClient` 不以对端存在为前提。`connect` 失败（`ENOENT`/`ECONNREFUSED`/`EACCES`）只计数并按 100 ms→2 s 退避，不抛异常、不退出；`try_take_up` 无数据返回 false；`queue_down` 在非 ACTIVE 时直接丢弃并计数，不排队。B4 的 `teleop-node` 依赖这个语义，在没有 RMCS 时照常启动 MQTT/录制/UI。

### I0 两端联调（0.5–1 天）

| 项 | 内容 |
|---|---|
| 目标 | 客户端 `ipc_probe` ↔ 真终端桥，分三级：Link 级 → RMCS executor 组件级 → `rmcs-runtime` 运行时 |
| 交付物 | 桥仓 `bridge_link_test`（无 ROS）+ `TerminalTestSource`/`TerminalTestSink`（测试组件）+ `config/terminal_test.yaml`；客户端 `ipc_probe`；联调脚本/记录 |
| 出口条件 | Link 级：握手、75/50 Hz、seq/缺口、`EAGAIN`、重连、版本不匹配、握手超时、截断/超长；组件级：`rmcs_executor` 加载 `TerminalBridgeRx` + 测试源/汇，`ipc_probe` 连上；运行时：`rmcs-runtime` root + 宿主 probe，socket/uid/peercred 符合 §6.3 |
| 验收 | 60 s 稳定；两端计数对齐；kill/restart；慢消费者；`rmcs-runtime` 验证清单全过 |

> **2026-11-21 进度**：Link 级（`bridge_link_test` ↔ `ipc-probe`）、组件级（`rmcs_executor` + `terminal_test.yaml`）、launch 级（`launch-rmcs` + `rmcs_bringup/config/terminal_bridge_test.yaml`，容器 RMCS + 宿主 probe）均已通过；10 s 客户端侧 `rx_up=750`、`tx_down=500`、`gaps=0`、`down_drop=0`。**未完成**：`rmcs-runtime` root / `0666` / `--peer-uid 0`、60 s 稳定、kill/restart、慢消费者、两端计数对齐。I0 仍为 🟡。
>
> B3/B4 在 I0 绿之后开始。桥仓 D0–D5 的顺序与测试见桥仓 `docs/design.md`；本计划不重复。

### B3 两个模拟器（1 天）

| 项 | 内容 |
|---|---|
| 目标 | 没有真实硬件也能产出数据；在 I0 非 runtime 部分通过后开始（runtime 挂起不阻塞） |
| 交付物 | `tools/teleop_sim/**`（假终端桥：75 Hz `UpData`、1 Hz `Health`、收 50 Hz `DownData`、断连/慢读/停发注入）、`tools/referee_sim/**`（Paho `MQTTAsync`：发 23 条下行 50/10/5/1 Hz；收 8 条上行并解码计数）、`scripts/sim-demo.sh`（`--dry-run`） |
| 出口条件 | 两个模拟器各自能独立跑；`referee_sim` 能收到 `teleop_sim` 之外任何客户端发的上行；容器内 `dev`/`ci` 全绿 |
| 验收 | `./scripts/sim-demo.sh --dry-run` 打印双方收发计数；CI 追加同一命令（5 s） |

> B3 **不做图传模拟**：UDP 3334 的假图传推迟到 M0 的前端视频联调。上行按 v1 口径收 **8 条**（`KeyboardMouseControl` 不实现）。
>
> 没有 `teleop-node` 时，`--dry-run` 用 `ipc-probe` 顶替节点的 IPC 侧、用 `mosquitto_pub` 发一条空 `CustomControl` 顶替“任意 MQTT 客户端”，因此 B3 可与 B4 解耦验收。

### B4 通信进程（B4a/B4b 完成）

| 项 | 内容 |
|---|---|
| 目标 | 端到端闭环 + 落盘；B2b 的 `ipc_client` 直接复用，本批补 MQTT/录制/uilink/组装 |
| 交付物 | `src/mqtt/**`、`src/record/**`、`src/uilink/**`（server 侧）、`src/node/main.cpp`、`src/core/log.hpp`、`packaging/systemd/teleop-node.service`、`tests/integration/test_end_to_end.cpp`、`tests/integration/test_no_rmcs.cpp`（无 RMCS 启动 + 恢复）（`src/core`/`src/ipc` 已在 B2b 落地） |
| 出口条件 | `sim-demo.sh` 起 mosquitto + 两个模拟器 + `teleop-node`，产出会话目录且含 `mqtt_up.pb.zst`、`mqtt_down.pb.zst`；单槽覆盖计数正确；`systemctl stop` 优雅退出；**无 RMCS 启动时 node 照常运行，RMCS 上线后自动恢复，不重启 node** |
| 验收 | `ctest -R integration`；`zstd -d` 后能看到记录；日志符合 [`logging.md`](logging.md)，不逐帧打印 |

#### B4b（B4 剩余部分，已完成）

> B4a 已交付数据面；B4b 只补展示链路和运维收口，不改 IPC/MQTT 线格式。

| 项 | 内容 |
|---|---|
| 目标 | `uilink` server + UI 指令/录制控制 + clientID 运行期修改 + systemd 实机验证 |
| 交付物 | `proto/ui_link.proto` 按架构 §7.3 对齐；`src/uilink/{ui_link,ui_server}.hpp`；`src/node` 接入 UI 连接/数据/健康/cmd；`tests/unit/test_ui_server.cpp`、`tests/integration/test_ui_link.cpp` |
| 出口条件 | 单 UI：Hello/Ack、32 通道表、23 路数据、1 Hz Health、RecordState、7 条指令 + 限速/队列满/未连接的结果码；`SET_CLIENT_ID` 先持久化，再自动停录并 finalize（停录失败回滚），立即重建 MQTT 连接；非法 ID/持久化失败不切换；录制中不会混入两个身份；无 UI 时 MQTT/录制不受影响 |
| 验收 | `ctest --preset dev` / `--preset ci` 全绿；SIGTERM/系统退出路径退出码 0 且录制已 flush；测试内 UI 客户端完成 hello→data→cmd→clientID 切换；宿主 systemd 实机停启待验收 |
| 估时 | 约 1–1.5 天 |
| 不做 | 录制滚动保留、真实桥 TestSource 冒烟（等 I0）、Qt 前端本体 |

### B5b 前端开发环境（已完成，2026-12-12）

| 项 | 内容 |
|---|---|
| 目标 | 26.04 开发机上用 24.04 `dev` 镜像完成 Qt/QML 前端开发：容器内窗口可显示到宿主，VS Code devcontainer 可用 |
| 前提 | 开发机无 GPU 也可；硬件解码不属于本批 |
| 交付物 | `dev` 镜像的 GUI 依赖（不新增 gui/gpu stage）；`docker/dev-shell.sh --gui`；`devcontainer.json` 显示挂载；`gui_smoke` + `gui-smoke.qml`；[验收记录](b5b-acceptance.md) |
| 出口条件 | Wayland 与 X11 软件窗口通过；`gui_smoke` 可运行；devcontainer 可启动；Qt/GStreamer/CJK 依赖可用；`ctest --preset dev` 全绿 |
| 验收 | 2026-12-12 已执行，记录见 [B5b 验收记录](b5b-acceptance.md) |
| 不做 | GPU 硬件解码、目标机 AppImage/deb；这些属于目标原生运行环境，不在 B5b |


### M3a 前端壳与运行形态（F0/F1，2026-12-14）

| 项 | 内容 |
|---|---|
| 目标 | 提供一个能打开并连接 UI link 的最小 `teleop-client` 桌面壳；完成 `teleop-node` 的 `systemd --user` 服务化、前端托盘常驻、桌面入口和用户级安装 |
| 交付物 | `src/uilink/ui_client.hpp`；`src/ui/{app_bridge,telemetry_store}.hpp`；`src/ui/qml/**`（主窗口、Theme、HealthPanel、HealthWindow、SettingsWindow）；`src/app/**`；`packaging/desktop/teleop-client.desktop.in`；`scripts/install-user.sh`；`src/ui/icons/teleop-client.png` |
| 出口条件 | 24.04 目标机：`teleop-node` unit active、登录自启、`kill -9` 自动拉起、`systemctl stop` 优雅退出；`teleop-client` 能握手并显示 LINK/IPC/MQTT/REC/Health，托盘菜单、关闭隐藏到托盘、第二实例唤回、node 控制、健康小窗和只读设置可用；`ctest` 的 dev/ci 全绿 |
| 验收 | 开发容器（Ubuntu 24.04）已执行：`ctest --preset dev` 24/24；新增 frontend CI 作业（dev 镜像）。**24.04 目标机的 systemd/托盘最终验收待执行** |
| 估算 | 3–4 天 |
| 不做 | 视频/完整遥测面板/Qt Charts/7 条指令表单/回放/AppImage/deb/主题切换/clientID 编辑 |

> 应用类使用 `QApplication`，因为托盘依赖 `QSystemTrayIcon`（QtWidgets）。`--smoke` 加载 QML 后退出，用于无显示器 CI；目标机 Qt 运行时仍需 24.04 的 Qt 6.4/QML 模块，AppImage 留到 M4。
>
> 托盘在 24.04 GNOME Wayland 实际显示、`systemctl --user enable/restart` 和真实目标机重启场景不在本容器的验证范围；交付记录中必须保留目标机验收项。

---

## 7. 验收与 DoD

**每批的通用 DoD**

1. `cmake --preset dev`、`--preset release`、`--preset ci` 三个都能配置；
2. `ctest --preset dev` 全绿；
3. 新增文件都有 SPDX 头（或已被 `REUSE.toml` 覆盖）；vendored 的 `tl::expected` 有 CC0 标注；
4. 文档第 9 节已更新；
5. 一个提交（或一组小提交）说明清楚做了什么；
6. B2 额外：`libs/teleop_ipc` 在**独立 CMake 工程**里 `add_subdirectory` 后能编过一个最小 TU（证明桥仓可以消费）；
7. B2b 额外：`ipc-probe --socket … --duration 10 --down-hz 50 --stats` 能连上真桥（单测用 socketpair 假 peer），打印握手/速率/计数；
8. I0 额外：两端联调的 Link/组件/运行时三级至少各跑一次，记录在桥仓；
9. 日志：正式运行日志符合 [`logging.md`](logging.md) 的 `[时间][类别][模块]` 格式，只输出必要状态。

**IPC 两端闭环验收（B2 + B2b + 桥仓 D0–D3 做完）**

```bash
ipc-probe --socket ~/.local/state/teleop/run/rmcs/control.sock \
          --duration 60 --down-hz 50 --stats
# 期望：handshake ok；up ≈75 Hz；down ≈50 Hz；steady-state drops/gaps 为 0
```

> 当前进度：Link/组件/launch 级已过（10 s，`rx_up=750`、`tx_down=500`、`gaps=0`）；上面的 60 s 与 `rmcs-runtime` root 还未跑，I0 仍为 🟡。

**第一批整体验收（B0–B4 与 B5a 做完）**

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
./scripts/sim-demo.sh            # 起 broker + 两个模拟器 + node
ls ~/.local/share/teleop/sessions/*/   # 应有 mqtt_up.pb.zst / mqtt_down.pb.zst
```

---

## 8. 风险与逃生口

| 风险 | 影响 | 逃生口 |
|---|---|---|
| 24.04 仓库缺 `libpaho-mqtt-dev` 或版本过老 | B4 卡住 | FetchContent 拉 Paho，或用 `libmosquitto` 顶一阵（接口窄，换起来只动 `src/mqtt`） |
| `protobuf_generate` 与 3.21 的 CMake 模块不兼容 | B1 卡住 | 改用 `protoc` 自定义命令生成，不依赖 `protobuf_generate_cpp` |
| 32 条消息里 `RadarInfoToClient` 原文有误 | 联调时解析失败 | 已按修正版实现；预留"两种都试"的容错分支（B1 里留 TODO） |
| 模拟器与真实协议偏差 | 到现场才发现 | B3 完成后，尽早用真裁判系统跑一次（§19 待定项 6） |
| 单槽实现走样（某处偷偷用队列） | 延迟随运行时长增长 | 代码评审 + B4 的"慢消费者"集成测试 |
| 手写 IPC codec 与 `.proto` 漂移 | 线上字节不一致 | `test_control_link` 用 `ipc.pb` 逐字节对照；改 proto 必须同时改 codec/测试 |
| 桥仓与客户端协议漂移 | 桥编不过或握手失败 | 桥仓 vendor 快照 + 显式同步；`docs/ipc-protocol.md` 是唯一契约；握手版本检查兜底 |
| `rmcs-runtime` root 下 socket 权限 | 节点连不上/peercred 拒绝 | 宿主目录 0700、socket 0666、桥 `allowed_uid=1000`、节点 `allowed_peer_uid=0`；按 dev-environment §6.3 清单验证 |

---

## 9. 进度记录

| 批次 | 状态 | 完成日期 | 备注 |
|---|---|---|---|
| B0 骨架 | ✅ 完成 | 2026-11-19 | 许可证 / REUSE / CMake + 五个预设 / 格式化配置 / README / 首个提交；`cmake --preset dev`、`--preset release` 均通过 |
| B1 协议层 | ✅ 完成 | 2026-11-19 | 32 条消息 + `topics.inc` + 两个内部链路 proto + `rm_proto` 编解码库（已改为 header-only）+ 23 个用例；在 Ubuntu 24.04 容器（protoc 3.21.12）里 `dev` 与 `ci`（`-Werror`）预设均全绿 |
| B5a 构建容器 | ✅ 完成 | 2026-11-19 | `docker/Dockerfile`（base/dev/ci）+ `build.sh` + `dev-shell.sh` + CI 骨架；容器内 `ci` 预 configure/build/ctest 全绿 |
| B2 IPC | ✅ 完成 | 2026-11-20 | `libs/teleop_ipc` 自包含库：frame/seqpacket/session/control_link/wire + vendored `tl::expected`；`test_frame`/`test_seqpacket`/`test_session`/`test_control_link`/`test_ipc_headers`；容器内 `dev` 与 `ci`（含头文件 `-Werror` smoke）全绿；独立 CMake 工程 `add_subdirectory` 可消费 |
| B2b 客户端 IPC | ✅ 完成 | 2026-11-21 | `src/core` + `IpClient` + `ipc-probe`；13 个客户端用例（握手/超时/版本/peercred/单槽/限速/`EAGAIN`/无桥退避）+ `test_core`；宿主 Debug/Release `-Werror` 全绿；Link/组件/launch 联调已过；I0 运行时见下一行 |
| I0 两端联调 | ⏸ 挂起 | 2026-11-22 | Link/组件/launch 和 60 B/600 s 基线已过；runtime 因 RMCS 运行时控制、下游 CustomByteBlock 消费未完成而挂起；恢复后补 root/权限/restart/慢消费者/两端计数 |
| B3 模拟器 | ✅ 完成 | 2026-11-29 | `teleop_sim`（75 Hz UpData / 1 Hz Health / 收 50 Hz DownData / 断连·慢读·停发注入）+ `referee_sim`（Paho `MQTTAsync`，23 路下行 85 msg/s、8 路上行解码计数）+ `sim-demo.sh --dry-run`；容器内 `dev`/`ci` 全绿，CI 增加 5 s dry-run；图传模拟推迟到 M0 |
| B4 通信进程 | ✅ 完成 | 2026-12-03 | **B4a+B4b 完成**：IPC ↔ MQTT ↔ 录制 + 单 UI 展示/控制；Hello/Ack、23 路单槽、Health、RecordState、7 条指令、录制控制、clientID 运行期切换；`dev`/`ci` 20/20；4 个集成测试；systemd 实机停启待宿主验收 |
| B5b 前端开发环境 | ✅ 完成 | 2026-12-12 | 单一 `teleop-dev:24.04`（Qt 6.4.2 / GStreamer 1.24.2）；Wayland 与 X11 `gui-smoke` 均通过；devcontainer 通过；QSG 为 llvmpipe（开发机无 `/dev/dri`，预期）；CJK 字体可用；`ctest --preset dev` 20/20；记录见 [b5b-acceptance.md](b5b-acceptance.md) |
| M3a 前端壳与运行形态 | 🟡 代码完成，待目标机验收 | 2026-12-14 | F0 前端壳 + F1 运行形态：UI link 客户端、TelemetryStore、QML 壳、托盘/桌面入口、systemd 用户服务安装脚本；dev 容器 `ctest` 24/24；frontend CI 作业；24.04 目标机 systemd/托盘验收待执行 |

> 状态用 ⬜ 未开始 / 🟡 进行中 / ✅ 完成 / ⏸ 挂起 / ⛔ 受阻。每批完成后在此追加一行结论（做了什么、没做什么、遗留什么）。
>
> B2 的协议与范围已在 v1.3 定稿并落地（代码见 `libs/teleop_ipc`）；B2b 已完成；I0 的非 runtime 部分已通过。终端桥另见其独立仓的文档，不计入本表。B3、B4a、B4b、B5b、M3a 代码已完成，下一阶段 M0；M3a 的 24.04 目标机 systemd/托盘验收待执行；I0 runtime 等外部依赖完成后再恢复。当前状态以 [项目现状（代码推断）](project-status.md) 为准。

### 9.1 延迟测量（2026-11-22）

已落地：

- `ipc-probe --latency`：桥发送 → 客户端接收的单向延迟；
- `ipc-probe --record PATH`：每帧 CSV + 自动 metadata JSON；
- `ipc-probe --rtt`：Echo token 回环；
- `tools/plot_latency.py`：时间序列、直方图、每秒 p50/p95/p99；
- 桥仓 `TerminalTestEcho` + `terminal_echo_test.yaml`：RTT 测试支持。

详细结果见 [延迟测试报告](latency-test-report.md)。

60 B 数据、600 s、不绑核基线：

```text
样本        44,925（75 warm-up）
payload_size 62（60 B 数据段）
p50         0.137 ms
p95         0.219 ms
p99         0.282 ms
p99.9       0.452 ms
max         3.42 ms
>1 ms       12 / 44,925
negative    0
```

120 s 短测（01）与它一致：p50 0.141 ms、p99 0.287 ms、p99.9 0.405 ms。

绑核对比（桥 CPU4 / probe CPU6、单边绑核、E-core 桥）显示：

- p50 最低约 0.095 ms；
- 但 p99 升到 1.0–1.4 ms，p99.9 约 3.0 ms；
- probe 绑 CPU6 是尾部恶化的主要来源；
- 当前综合建议：**不绑核**，600 s 基线已完成（00）；绑核需要 CPU 隔离后再做。

早期 10 min 的 6 B envelope 记录只作为工具调试历史，不再作为 60 B 基线。RTT 只作为测试工具保留，不作为本轮验收重点。

### 9.2 计划调整（2026-11-22）

RMCS 运行时控制负责人和下游 `CustomByteBlock` 消费组件尚未完成，I0 runtime / 桥 D5 暂时挂起：

- 不把 I0 标为完成，也不把 D5 标为完成；
- 保留恢复条件：
  1. `rmcs-runtime` 能加载 `TerminalBridgeRx`；
  2. 生产作者能产生 `CustomControl`；
  3. 下游能消费 `CustomByteBlock`；
  4. socket/uid/peercred 权限清单通过；
  5. 600 s、restart、慢消费者、两端计数对齐。
- B3（两个模拟器）已完成；当前推进 B4（`teleop-node`）；
- B4 结束前用真实桥 `terminal_test.yaml` 做一次 TestSource 冒烟，不把 `teleop_sim` 当作真桥验收；
- 外部依赖到位后恢复 I0 runtime，再进入生产验收。

### 9.3 B4a 落地（2026-12-02）

- `src/core`：`log.hpp`（spdlog async、`[ssss][LEVEL][MODULE]`）、`config.hpp`（TOML + clientID 状态文件）、`realtime_ns()`；
- `src/mqtt`：`MqttClient`（单连接、23 路订阅、QoS0/1、退避、订阅恢复、clientID 重建）、`UpstreamQueue`（7 条指令 FIFO 32/限速）；
- `src/record`：`proto/record.proto`、`Writer`/`Reader`（16 B 头在 zstd 流内、尾部截断容忍）、`Manifest`、`Recorder`（有界队列 + 写线程 + 会话目录）；
- `src/node`：`teleop-node` 主循环（epoll + signalfd）、IPC↔MQTT↔录制组装、无 RMCS 退避恢复、`--duration`；
- `scripts/sim-demo.sh`：默认全链路（broker + 两个模拟器 + node + 录制断言），保留 `--dry-run`；
- 测试：`test_record`、`test_mqtt_client`、`integration_end_to_end`、`integration_no_rmcs`；`dev`/`ci` 18/18 全绿；CI 加 5 s 全链路；
- 容器：`APT_MIRROR`（国内镜像）+ 代理透传 + oh-my-zsh 失败降级；
- 未做：`uilink`/UI 指令、录制滚动保留、真实桥 TestSource 冒烟（等 I0）。

### 9.4 B4b 落地（2026-12-03）

- `proto/ui_link.proto`：补齐 `ChannelDef.downlink`、`UiHelloAck.client_id`、`UiHealth` 连接/录制/UI 丢弃字段、`UiRecordState.error`、`UiSetClientId` 与 0–8 结果码；
- `src/uilink`：`ui_link.hpp`（常量/能力位/命令回调）+ `ui_server.hpp`（单 UI、2 s 握手、32 通道表、23 路单槽、seq/drops、Health、RecordState、7 条指令、延迟 ack）；
- `src/node`：UI listener 接入主循环；显式优先级（IPC 上行 → UI 指令 → UI 展示，展示每轮 8 帧/16 KiB 预算）；`UpstreamQueue` 正式接入；Health 延迟/阻塞/丢弃统计；`SET_CLIENT_ID` 持久化→停录→重连状态机；
- `src/record`：`RecorderErrorCode` + `UiRecordState.error` 映射；
- 测试：`test_ui_server` 6 例（握手/单 UI/单槽/指令/延迟 ack/状态/版本）、`integration_ui_link`（真实 broker + referee-sim + node，覆盖数据下行、录制启停、MapClick 指令到 referee、clientID 切换/持久化/非法 ID）；`dev`/`ci` 20/20；
- 未做：Qt 前端本体、录制滚动保留、真实桥 TestSource 冒烟、宿主 systemd 实机停启。

### 9.5 PR #2 CodeRabbit 修复（2026-12-04）

- 逐条核对 PR #2 的 20 条 Major、25 条 Minor、1 条 Nitpick；结论和未修复项见 [CodeRabbit 修复记录](coderabbit-pr2-fixes.md)。
- 修复 27 条必须项：配置类型错误、SUBACK 全量校验、断线句柄退役、clientID `WaitingRetire`、状态文件原值回滚、shutdown 回滚、zstd 输出 drain、Recorder 状态竞态、flush/marker/manifest 错误传播、会话计数、manifest 目录 fsync、Writer fsync、UI socket 安全检查、UI 可靠控制队列、CMake 目标守卫、测试子进程宽限、teleop_sim 路径检查、epoll 退出码、UI 限速时间。
- 额外修复 `start_subscribe()` 主题重复 push 导致 topic/qos 数组长度不一致的问题。
- `test_config` 增加类型错误、显式缺失配置、状态文件快照/恢复用例；`test_record` 增加跨会话计数、zstd 输出边界、final/periodic manifest 故障用例；`test_ui_server` 增加 socket 路径安全用例；`integration_ui_link` 增加停录失败回滚原状态文件用例。
- `dev`/`ci` 20/20；`TELEOP_BUILD_TOOLS=OFF` + `BUILD_TESTING=ON` 可配置。

---

### 9.6 PR #2 第二轮 CodeRabbit 修复（2026-12-04）

- 第二轮 review 在 `cc9aaa2` 上提出 6 Major、5 Minor、1 Nitpick，已全部处理。
- 配置状态快照改为检查流状态的读取循环并捕获 I/O 异常；manifest 返回“未替换/已替换未同步”结果；reader 保留 zstd 帧结束状态。
- Recorder 在 `Error` 下拒绝重复 STOP，超长下行计数与状态转换同锁；shutdown 不再等待 `Inactive` 5000 ms。
- Paho 句柄销毁改后台线程，`retiring()` 门控重连和 `WaitingRetire`；MQTT 改逐主题订阅，不再读取无长度信息的 `qosList`。
- UI 集成测试显式隔离 XDG 目录，等待 `active && session_dir` 后再注入写入故障；`test_config` 补缺失快照删除分支。
- 架构文档补充切换期间 `PUBLISH` 返回 8、回滚恢复失败为尽力而为；`dev`/`ci` 20/20。

### 9.7 B5b 前端开发环境验收（2026-12-12）

- `docker/Dockerfile`：GUI 依赖并入 `dev`（Qt 6.4、QML、GStreamer 1.24、VA-API、CJK 字体、平台插件）；`ci` 不变；
- `docker/dev-shell.sh`：`--gui` 挂 X11/Wayland/D-Bus；无 `/dev/dri` 时打印警告并使用软件渲染；
- `.devcontainer/devcontainer.json`：VS Code 容器带入 Wayland/X11 环境；
- `tools/gui_smoke` + `tools/gui-smoke.qml` + `scripts/gui-smoke.sh`：最小 Qt Quick 窗口；
- 验证：`teleop-dev:24.04`（`sha256:6ae5454b…`）；Qt 6.4.2 / GStreamer 1.24.2；Wayland 与 X11/xcb 均 `gui-smoke window ready`；devcontainer 窗口通过；`QSG_INFO` 为 llvmpipe（开发机无 `/dev/dri`，预期）；`qml6glsink` / `avdec_h265` / `x265enc` / CJK 字体可用；`ctest --preset dev` 20/20；
- 记录：[b5b-acceptance.md](b5b-acceptance.md)；
- 不做：GPU 硬件解码、目标机 AppImage/deb（属于目标原生运行环境，不在 B5b）。

---

## 10. 变更记录

| 版本 | 日期 | 说明 |
|---|---|---|
| v1.0 | 2026-11-19 | 首次定稿：六批次划分、技术选择、命名约定、验收标准 |
| v1.1 | 2026-11-20 | IPC 契约与桥边界回填：`teleop_ipc` 自包含 + 手写 IPC codec + `wire`；`tl::expected` vendor；B2 交付物/验收更新；原 AT-Bridge 更名 `rmcs_terminal_bridge` 并移出本计划（独立仓/文档）；新增 `docs/ipc-protocol.md`；rmcs-runtime 部署风险 |
| v1.2 | 2026-11-20 | 调整为 **IPC 两端优先**：新增 B2b（`core` 最小集 + `ipc_client` + `ipc_probe`）与 I0（客户端 probe ↔ 终端桥三级联调）；桥仓 D0–D3 并行；B3/B4 后置；`ipc_probe` 进目录/命名/DoD/进度 |
| v1.3 | 2026-11-20 | B2 落地：`libs/teleop_ipc` 自包含库 + 5 个测试 + 头文件 `-Werror` smoke；库命名空间定为 `teleop::link`（避免与生成的 `teleop::ipc` 冲突）；容器内 `dev`/`ci` 全绿；B2b 待开始 |
| v1.4 | 2026-11-20 | 桥仓改为 **vendored `teleop_ipc`**：整库快照 + `add_subdirectory`，删除 FetchContent/SOURCE_DIR 依赖；共享 IPC 文档升 v1.1；桥仓构建不再访问 Alliance-Terminal |
| v1.5 | 2026-11-20 | **B2b 落地**：`src/core`（clock/error/`LatestValueRegister`）+ `IpClient`（单 IPC 线程、握手/退避/单槽/有界下行队列/健康/计数）+ `ipc-probe`；无 RMCS 时保持 `DISCONNECTED` 并退避；新增 `test_core`/`test_ipc_client`；架构 §4.3/§5.9/§5.10 同步单线程、无 RMCS、失败分类口径 |
| v1.6 | 2026-11-21 | 文档跟进：B2b 标完成；I0 标进行中并记录 Link/组件/launch 通过、10 s 750/500、无 gaps/drop；剩余 `rmcs-runtime` root/60 s/restart/慢消费者/两端计数；B3/B4 仍未开始 |
| v1.7 | 2026-11-21 | 新增日志规范 [`logging.md`](logging.md)：`[时间][类别][模块]详情`、模块/级别约定、只记必要状态；B4 交付物加 `src/core/log.hpp`，DoD 加日志格式检查 |
| v1.8 | 2026-11-22 | 延迟测试工具落地：`ipc-probe --latency/--record/--rtt` + `tools/plot_latency.py` + 桥仓 Echo；早期 10 min 6 B 记录只作为工具调试历史 |
| v1.9 | 2026-11-22 | 新增 [延迟测试报告](latency-test-report.md)：60 B/120 s baseline 与 01–06 绑核对比；不绑核 p50 0.141 ms、p99 0.287 ms、p99.9 0.405 ms；绑核 p50 更好但尾部明显变差；当前建议不绑核，600 s 复测待做 |
| v1.10 | 2026-11-22 | 项目进度整理：I0 补记 60 B/120 s 延迟基线；README 当前进度同步；下一阶段仍是 I0 runtime/600 s，之后 B3/B4 |
| v1.11 | 2026-11-22 | 600 s 不绑核基线完成（00）：p50 0.137 ms、p99 0.282 ms、p99.9 0.452 ms、max 3.42 ms、>1 ms 12/44,925；120 s 结果一致；README/计划/报告同步 |
| v1.12 | 2026-11-22 | 计划调整：I0 runtime / 桥 D5 因 RMCS 运行时控制和下游消费未完成而挂起；B3/B4 优先；保留 I0 恢复条件，并要求 B4 结束前用真实桥做 TestSource 冒烟 |
| v1.13 | 2026-11-29 | **B3 落地**：`teleop_sim` + `referee_sim` + `sim-demo.sh --dry-run`；`referee_sim` 用 Paho `MQTTAsync`（同步 API 的 QoS1 publish 约 90 ms/条，会拖垮 50 Hz）；23 路下行 85 msg/s、8 路上行；base 镜像加 `libpaho-mqtt-dev`；CI 加 5 s dry-run；**B3 不做图传模拟**，推迟到 M0；架构文档上行口径 9→8 |

| v1.14 | 2026-12-02 | **B4a 落地**：`teleop-node`（IPC/MQTT/录制）、`record.proto` + zstd 会话文件、clientID 热切换、`sim-demo.sh` 全链路、3 个集成测试、CI 全链路；依赖改为 spdlog/zstd/toml++ 系统包；B4b（uilink）未开始 |
| v1.15 | 2026-12-03 | **B4b 落地**：`ui_link.proto` 定稿；`UiServer`（单 UI/23 路单槽/1 Hz Health/RecordState/7 条指令/延迟 ack）；node 显式优先级；clientID UI 修改 + 持久化回滚；新增 `test_ui_server`、`integration_ui_link`；`dev`/`ci` 20/20；B4 完成 |
| v1.16 | 2026-12-04 | **PR #2 审查修复**：修复 27 条必须项（配置类型、订阅校验、Paho 句柄退役、clientID/状态文件回滚、录制错误传播、UI socket/可靠控制队列、CMake 目标守卫等）；新增 [修复记录](coderabbit-pr2-fixes.md)；`dev`/`ci` 20/20；19 条可选项保留并标注“仅代码审查，未具体实测” |
| v1.17 | 2026-12-04 | **PR #2 第二轮审查修复**：第二轮的 12 条（6 Major/5 Minor/1 Nitpick）全部处理；manifest 替换状态、zstd 帧结束、Recorder Error、Paho 后台退役、逐主题订阅、XDG 测试隔离等；`dev`/`ci` 20/20 |
| v1.18 | 2026-12-04 | **B5b 代码落地**：GUI 依赖并入 24.04 `dev` 镜像；`dev-shell.sh --gui`；devcontainer 显示挂载；`gui_smoke` + `gui-smoke.qml`；软件 Qt 窗口通过；GPU 验收留 24.04 + `/dev/dri` 目标机 |
| v1.19 | 2026-12-12 | 新增 B5b 与 runtime 验收方案草稿；v1.20 将 B5b 部分收敛为实际执行记录 |
| v1.20 | 2026-12-12 | **B5b 收口**：B5b-dev 验收完成（Wayland/X11/devcontainer、Qt/GStreamer/CJK、20/20），记录见 [b5b-acceptance.md](b5b-acceptance.md)；明确单一 `dev` 镜像、不新增 GPU stage；GPU 硬件解码/目标 AppImage 移出 B5b |
| v1.21 | 2026-12-14 | **M3a 前端壳与运行形态（F0/F1）代码落地**：UI link 客户端、TelemetryStore、QML 壳、托盘/桌面入口、systemd 用户服务控制与安装脚本；dev 容器 `ctest` 24/24；新增 frontend CI 作业；24.04 目标机 systemd/托盘验收待执行 |
| v1.22 | 2026-12-15 | 新增 [项目现状（代码推断）](project-status.md)；同步开发容器文档 v0.6、M3a 前端 CI 与 Qt/版本引用的旧口径；M3a 仍为代码完成、目标机验收待执行 |
