# Agent.md · 给 AI 助手的工作约定

> 本仓库（`Alliance-Terminal` v1）的 AI 助手行为规范。每次接手任务先读本文，再读设计文档。
> 规则与设计文档冲突时以本文为准；本文未覆盖的事项，先向用户确认。

---

## 1. 项目一句话

RoboMaster 自定义终端的操作端客户端（Linux / C++20 / Qt6 QML）：双进程架构（`terminal-node` 守护进程 + `terminal-client` 桌面前端），桥接本地 RMCS（UDS）与裁判系统（MQTT），接收低延迟 HEVC 图传、后台同步内录与主界面回放，并提供双画板自定义布局与免编译第三方 Mod 卡片体系。

---

## 2. 必读文档（按顺序）

| 顺序 | 文档 | 看什么 |
|---|---|---|
| 1 | `docs/refactor-plan.md` | 需求基线、业务范围与用户约束 |
| 2 | `docs/architecture-design.md` | 总体架构、模块契约、图传/内录/Mod/打包方案，**改动前必看** |
| 3 | `docs/v1-implementation-plan.md` | 当前里程碑（M0–M6）、交付物与验收标准 |

---

## 3. 硬性规则（违反即返工）

### 3.1 提交前纪律（不许自动提交或推送）
- **永远不要自己执行 `git commit` / `git push`**，除非用户明确要求。
- 完成一阶段工作后仅汇报结果，改动留在工作区等待用户审阅与提交。
- **在执行 `git commit` 之前，必须使用仓库根目录的 `.clang-format` 对全部改动/涉及的 C/C++ 源码执行一次 `clang-format` 格式化**（排除 `protoc` 生成文件与三方目录）。
- 用户要求撤回提交时，使用 `git reset --mixed HEAD~1`（保留工作区文件），**禁止 `--hard`**。

### 3.2 提交信息格式
```text
Add video frame reassembler

- Parse 8-byte big-endian header on UDP 3334
- Filter late fragments with mod-2^16 window
```
- 必须英文；首行首字母大写、动词开头（`Add` / `Fix` / `Update` / `Remove` / `Refactor` / `Document`）。
- 首行 ≤ 72 字符；**不写** `feat:` / `fix:` / `chore:` 等前缀。
- 正文使用短横线列出变更要点，一条一行；模板见 `.gitmessage`。

### 3.3 分支约定
- **`v1.0` 是从零开启的独立分支（orphan branch）**，不继承 `origin/main`（v0）的提交历史；不要把 `v1.0` rebase 或 merge 到 v0 历史。
- v1 重构工作统一在 **`v1.0`** 分支（或从 `v1.0` 切出的功能子分支并合回 `v1.0`）进行。
- **`main` 受保护，禁止直接推送 `main`**。

### 3.4 命名禁令
- **全仓禁止使用 `teleop` 一词**（包括目录、文件名、CMake target、宏、命名空间、配置键、进程与服务名）。
- 统一使用 `Alliance-Terminal`、`alliance-terminal`、`terminal-node`、`terminal-client`、`terminal::*`。

### 3.5 代码坚持 header-only
- **一个组件 = 一个 `.hpp`**，声明与实现同文件，函数 `inline`。
- 不创建成对的 `.hpp` + `.cpp`。
- 只有三类文件可以是 `.cpp`：可执行入口 `main.cpp`、测试文件、`protoc` 生成的 `.pb.cc`。
- 库一律使用 CMake `INTERFACE` target；头文件中的全局对象必须 `inline`。

### 3.6 注释能省则省
- **只写“为什么”和“约束”**：单位、上下限、线程安全、所有权、协议边界与非直观取舍。
- 不写“是什么”的废话注释；公共头文件函数契约简明标出失败返回与线程模型；不留注释掉的死代码。

### 3.7 先问再改
- 修改协议、架构边界、引入新三方依赖或调整目录结构前**先确认**。
- 拿不准就直接问，不要猜；若做了假设必须在回复中明确标注。

### 3.8 阶段收尾与文档归属
- 汇报顺序：**结论 → 验证结果（命令 + 关键输出）→ 设计取舍 → 下一步**；不擅自开启下一里程碑。
- 所有项目文档只放在本仓 `docs/` 或仓内约定位置，不得放在父级目录。

---

## 4. 数据流与模块铁律

1. **进程边界隔离**：
   - 仅 `terminal-node` 接触本地 RMCS UDS、裁判系统 MQTT 与 UDP 3334 图传；`terminal-client` 三者均不直接碰。
   - `terminal-node` 的链接闭包**禁止出现 Qt**（允许链接 FFmpeg `libavformat` / `libavutil` 做零重编码 MKV 封装）。
2. **协议真源与透明转发**：
   - 官方 32 条 topic 仅有一份真源（`proto/rm/terminal.proto` + `proto/topics.inc`），禁止自造 topic。
   - `CustomControl` / `CustomByteBlock` 转发路径一字节不改，客户端不解析其内部业务结构（`terminal-node` 仅允许轻量窥探 `GameStatus.current_stage` 用于开赛自动录）。
   - 不实现 `KeyboardMouseControl` 采集与发送。
3. **优先级、有界队列与防误发**：
   - 显式优先级：RMCS 上行 > UI 7 条白名单指令 > UI 下行展示与录制。
   - 线程间交接只允许单槽最新值或有界队列，**严禁无界队列**；每个丢弃点必须有计数器并在健康度/录制中可见。
   - MQTT 断连立即清空 UI 上行指令队列并在后台线程退役旧句柄，严禁重连后补发旧指令。
4. **图传低延迟红线（FFmpeg + Qt6 `QVideoSink`）**：
   - 图传技术栈统一采用 **FFmpeg（`libavcodec` + `libavformat` + `libavutil` + VA-API）+ Qt6 `QVideoSink`**，**不引入 GStreamer**。
   - 重组器已按 `frame_id` + `frame_bytes` 输出完整 HEVC Annex-B 访问单元，解码前**禁止经过 `av_parser_parse2`**。
   - 收包与重组在 `terminal-node` 独立线程用 `recvmmsg` + 预分配环形缓冲完成；**禁止热路径逐帧同步打印文本日志**；解码优先 VA-API 硬解，软解回退 `FF_THREAD_SLICE` + `AV_CODEC_FLAG_LOW_DELAY`。
   - **禁止 `sws_scale` 转 RGB 与 GUI 线程 CPU `QImage::scaled()`**，YUV→RGB、缩放及可选 180° 旋转全部交由 GPU（`QVideoSink` / QML `VideoOutput`）。
5. **独立录制与配置热更新红线**：
   - 原始图传直录（`video.mkv`）与协议数据录制（`mqtt_up/down.pb.zst`）同会话、同单调时间轴，且**不依赖前端存活**（前端未开或崩溃重启均不中断）。
   - 运行期修改 `ClientID` 与连接参数（MQTT 地址 / 图传端口 / 本地 UDS 路径）必须原子写盘、支持回滚并立即自动重连，且**不中断当前录制**。
   - 录制线程定时检查磁盘空间（预警提示 + 红线安全封盘），满队列宁可丢录不阻塞通信与图传。
6. **卡片与 Mod 沙盒红线**：
   - 内置卡片与第三方免编译 Mod 走**同一套 Card 契约**，共享 `grid`（网格拼接）与 `hud`（16:9 图传叠加）双画板机制。
   - 第三方 Mod 仅能通过绑定自身 `modId` 的独立 `ModApiProxy` 访问数据与上行；上行必须过四道门禁（官方 7 条 UI 指令白名单 + `manifest.json` 权限声明 + 非布局编辑且非回放态 + 后端限速队列）。
   - 单张 Mod 卡片报错仅在自身卡槽隔离并提示（外层 `clip: true`），不得拖垮其他卡片与通信进程；前端启动需具备崩溃安全模式兜底。
7. **范围红线（不擅自扩范围）**：
   - 仅支持 Linux；不支持多屏拆分；不考虑 NVIDIA 独显容器兼容；离线导出带 UI / HUD 的视频成片留到 v1 之后。

---

## 5. 代码风格

### 5.1 命名
| 对象 | 规则 | 示例 |
|---|---|---|
| 类型 / 类 / 结构体 | `PascalCase` | `TopicDef`、`LatestValueRegister` |
| 函数 / 方法 / 变量 | `snake_case` | `decode()`、`t_recv_ns` |
| 类成员 | `snake_case` + 尾下划线 | `logger_`、`queue_` |
| 常量 / `constexpr` | `k` + `PascalCase` | `kTopicCount`、`kMaxFrameBytes` |
| 命名空间 | 小写 | `terminal::core`、`rm::proto` |
| 枚举值 | `PascalCase`（`enum class`） | `Direction::Up` |
| 文件名 | `snake_case` | `codec.hpp` |
| 宏 | 全大写（除 X-macro 外尽量不用） | `X(...)` |

### 5.2 单位、类型与资源
- **单位进名字**：`t_recv_ns`、`timeout_ms`、`rate_hz`、`len_bytes`、`free_mib`；不写裸 `timeout`、`latency`。
- 协议字段一律定宽整数（`std::uint32_t` 等）；禁止隐式窄化，优先花括号初始化。
- 全程 RAII，禁止裸 `new`/`delete`、`detach`；fd、FFmpeg 句柄等必须用 RAII 包装。
- 非 Qt 模块**禁用异常**，错误一律 `tl::expected<T, Error>`；Qt 层（`src/client`）允许使用 Qt 信号槽与异常，`main()` 顶层可兜底 `catch`。
- 禁止 C 风格强转；`reinterpret_cast` 仅允许用于协议/UDP/FFmpeg 边界并注释理由。
- 头文件规则：`#pragma once`；禁 `using namespace`；单参构造 `explicit`；函数与全局常量 `inline`；include 按「标准库 → 第三方 → 本项目」分组并组内排序。

---

## 6. 架构与测试约束

| # | 约束 |
|---|---|
| 1 | **依赖单向**（CMake 强制）：`core ← ipc/mqtt/video/record/uilink ← node` |
| 2 | **外部输入先验长度再解析**：IPC 帧 ≤ 64 KB、UDP 包 ≤ 1400 B、单视频帧 ≤ 4 MB；未知字段/topic 计数并安全忽略 |
| 3 | **统一时钟**：业务代码只用 `core::now_ns` / `core::NowFn`（可注入假时钟），不直接调 `clock_gettime`；`CLOCK_REALTIME` 仅用于墙钟映射 |
| 4 | **数据源统一**：实盘与主界面回放共用数据源抽象，回放期全链路禁发上行指令 |
| 5 | **存储版本化**：`manifest.json` 带 `schema_version`，录制文件支持崩溃截断可恢复读取 |
| 6 | **测试铁律**：协议必有 golden bytes + 回环测试；时间相关测试注入假时钟、**禁止 `sleep`** |
| 7 | **构建门禁**：每阶段收尾 `dev` 与 `ci`（`-Werror`）预设全绿；延迟与帧率结论仅在 `release` 预设得出 |

---

## 7. 构建、容器与发行基线

- **唯一开发与构建容器基线**：**Ubuntu 24.04**（GCC 13 / CMake 3.28 / Qt 6.4 / FFmpeg 6.1 / protobuf 3.21）。
- **测试与支持发行版**：Ubuntu 24.04 与 Ubuntu 26.04；通过 `package` 预设（`$ORIGIN/../lib` RPATH）在 24.04 中构建自包含产物，统一封装 `.deb`、`.tar.gz`、`AppImage`（双入口 `--node`）通吃两个 Ubuntu 版本。
- 常用容器命令：
  ```bash
  ./docker/build.sh dev
  ./docker/dev-shell.sh --gui
  ./docker/dev-shell.sh -- bash -lc 'cmake --preset ci && cmake --build --preset ci -j"$(nproc)" && ctest --preset ci'
  ```
- **不要混用宿主与容器的 `build/<preset>` 缓存**；新增库目录时把公共 include 根加入顶层 `CMakeLists.txt` 的 `include_directories()` 以保证 `clangd` 正常索引头文件。

---

## 8. 沟通方式

- 使用中文回复，**先说结论，再给细节**。
- 长内容用表格或清单，不写冗长散文。
- 不确定就先问；每阶段完成给出清晰的“下一步”，等待指令后再继续。
