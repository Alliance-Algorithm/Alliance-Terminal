# PR #2 CodeRabbit 审查修复记录

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-04 |
| PR | [#2](https://github.com/Alliance-Algorithm/Alliance-Terminal/pull/2) |
| 审查基线 | `3f2575f`（首轮）、`cc9aaa2`（第二轮） |
| 本轮范围 | 两轮 review 的必须项；首轮 27 项、第二轮 12 项；可选/暂缓项保留在本文档 |
| 验证环境 | `teleop-dev:24.04`，Ubuntu 24.04，GCC 13.3，Release/Debug 预设 |

> **口径说明：** “未修复”项只来自 CodeRabbit 的代码审查和本轮的静态核对，**没有做具体运行复现或故障注入**；本文档统一标注为“仅代码审查，未具体实测”。这些项不表示已确认在当前版本稳定触发。

---

## 1. 第一轮必须项：已修复（27 项）

| ID | 问题 | 修复内容 | 验证 |
|---|---|---|---|
| M1 | README/Agent 宿主依赖缺 `mosquitto` | README、Agent 的 apt 安装命令加入 `mosquitto`、`mosquitto-clients` | 文档检查 |
| M2 | 配置键存在但类型错误时静默使用默认值 | `read_string`/`read_int` 区分缺失、正确、类型错误；类型错误返回带字段名的配置错误 | 新增 `test_config` 错误类型用例 |
| M3 | 批量订阅忽略每个 SUBACK 的 `qosList` | 最终改为逐主题订阅，每项只读单订阅 `alt.qos`；任一失败走重连；同时删除 `start_subscribe` 中重复 push 主题的旧 bug（R2-11 进一步收口） | `integration_mqtt_client`、`integration_ui_link` |
| M4 | 断线后复用含旧 publish 的 Paho 句柄 | `handle_lost()` 异步退役旧句柄，重新建连；旧 QoS1 请求不再跨重连发出（R2-6 移出主循环） | `integration_mqtt_client` 重连用例 |
| M5 | 切 clientID 后旧句柄尚未销毁即可开始新录制 | 新增 `WaitingRetire` 状态，旧句柄 generation 变化且 `retiring()` 结束前拒绝 START/PUBLISH/SET_CLIENT_ID；不再在 `apply` 后立即回 `Idle` | `integration_ui_link` 的录制中切 ID；旧句柄竞态为代码核对 |
| M6 | 回滚恢复运行时 ID，不是状态文件原值 | 覆盖前保存原始文件内容/是否存在；失败时恢复原内容，原文件不存在则删除 | 新增 `test_config` 快照/恢复用例、`integration_ui_link` 停录失败回滚原文件用例 |
| M7 | SIGTERM 时 pending clientID 切换未完成/回滚 | 退出时若仍处于 `StoppingRecord`，回滚状态文件并放弃未 ack 的切换；已 ack 的切换保持新 ID | 代码核对；无 shutdown 专项集成测试 |
| M8 | reader 输入耗尽后未取完 zstd 输出 | 用帧结束状态驱动 drain；仅在帧未结束且输出满时继续，输入耗尽且无进展时回外层读 | 新增 `test_record` 跨 64 KiB 输出边界用例；现有截断测试（R2-3 进一步收口） |
| M9 | Recorder `start()` 的 Starting 状态发布晚于 worker 可见 | 在 `queue_mutex_` 内同时发布 pending 和 `Starting`，再唤醒 worker | `test_record` |
| M10 | 周期 flush 失败被忽略 | flush 失败调用 `fail_session()`，不再继续写正常 manifest | 代码核对；无 flush 故障注入 |
| M11 | stop marker 失败后仍标记 finalized | `write_marker_to_both` 返回失败，`stop_session()` 立即退出；错误 manifest 由 `fail_session()` 写 | 代码核对；无 marker 故障注入 |
| M12 | 会话 manifest 写入进程累计计数 | 新增每会话计数；manifest 用 session 计数，`stats()` 仍为进程累计 | 新增 `test_record` 两次 start/stop 用例 |
| M13 | 最终 manifest 写失败仍报告正常停止 | 最终 manifest 失败置 `Error` 并设置错误码，不再发布 `Inactive` | 新增 `test_record` 临时路径被目录占用的故障用例 |
| M14 | 周期 manifest 失败后状态不明确 | 周期 manifest 失败直接 `fail_session()`，关闭 writer、清队列并写错误 manifest | 新增 `test_record` 周期 manifest 故障用例 |
| M15 | Writer::close 忽略 fsync/close 错误 | 保留压缩结束、fsync、close 的首个错误；全部成功才返回成功 | `test_record`；fsync 故障路径无注入 |
| M16 | UI `open()` 无条件 unlink 配置路径 | 先 `lstat`：普通文件拒绝；socket 先探测，活跃则拒绝，仅确认 stale 才 unlink | 新增 `test_ui_server` 普通文件/活跃 socket 用例 |
| M17 | UI ACK/RecordState 遇到 EAGAIN 直接断连 | 增加有界可靠控制队列；ACK/RecordState 排队重试，控制队列未清空时不发 UI 数据；健康仍可丢 | 现有 `test_ui_server`、`integration_ui_link` |
| M18 | `BUILD_TESTING=ON` + `TELEOP_BUILD_TOOLS=OFF` 配置失败 | 只注册依赖目标存在的集成测试；缺 simulator 时跳过并打印 STATUS | 单独配置 `tools=OFF + BUILD_TESTING=ON` 通过 |
| M19 | 测试子进程清理无等待上限 | SIGTERM 后有限宽限，超时 SIGKILL；Child/Broker 共用 | `ctest` 集成测试 |
| M20 | teleop_sim 无条件 unlink 非 socket 路径 | `lstat` 后仅删除 socket；活跃 socket 先探测并拒绝；普通文件/未知类型拒绝 | 手工验证普通文件与活跃 socket 均返回 2 |
| m1 | manifest 父目录 fsync 失败被忽略 | `write_manifest()` 传播目录 open/fsync 错误，并返回 replaced 标记 | `test_record` 正常路径；故障路径无注入（R2-2 进一步收口） |
| m2 | `fail_session()` 先写 manifest 后结算队列 | 先置 Error、关闭 writer、清队列并累计丢弃，再写错误 manifest | 代码核对；无故障注入 |
| m7 | 文档 result=8 与“ACK 后重建失败”矛盾 | 架构文档改为：ACK 前持久化/准备失败=8；ACK 后重连失败走 health/日志 | 文档检查 |
| m8 | 停录窗口内已接受记录可能丢失 | `stop()` 在 `queue_mutex_` 内发布 `Stopping`，关闭入队窗口 | `test_record`；窗口竞态为代码核对 |
| m18 | 显式 `--config` 不存在时静默用默认配置 | `load_config_file` 增加 `allow_missing`；显式路径不存在返回配置错误 | 新增 `test_config` 用例 |
| m20 | epoll_wait 非 EINTR 错误退出码为 0 | 故障路径记录并返回 1；正常停止仍返回 0 | 代码核对；无 epoll 故障注入 |
| m21 | UI 指令限速使用循环开头时间 | 每次 `try_take` 前重新取 `now_ns`，录制时间使用同一时间 | `integration_ui_link` |

### 额外修复（不在 CodeRabbit 清单内）

- `MqttClient::start_subscribe()` 原先把每个 topic 重复 push 一次，但 QoS 只 push 一次，导致 `subscribeMany` 的 topic/qos 数组长度不一致。该问题在修 M3 时发现并修复，已由 `integration_mqtt_client` 覆盖。

---

## 2. 第二轮 review：已修复（12 项）

CodeRabbit 于 `cc9aaa2` 上完成第二轮增量 review，提出 6 Major、5 Minor、1 Nitpick。本轮全部处理。

| ID | 严重度 | 位置 | 修复 | 验证 |
|---|---|---|---|---|
| R2-1 | Major | `src/core/config.hpp` | 状态快照改用检查流状态的读取循环，并捕获 `ios_base::failure`，I/O 失败返回 `Io` | `test_config` 快照用例 |
| R2-2 | Major | `src/record/manifest.hpp` | `write_manifest` 返回 `replaced` 标记；目录 fd 在 rename 前打开，区分未替换与已替换未同步 | `test_record` manifest 用例 |
| R2-3 | Major | `src/record/reader.hpp` | 保留 `ZSTD_decompressStream` 的帧结束状态；仅在帧未结束且输出满时继续排空，空输入无进展回外层读输入 | `test_record` 截断/输出边界用例 |
| R2-4 | Major | `tests/integration/test_ui_link.cpp` | 节点子进程显式隔离 `XDG_STATE_HOME`/`XDG_CONFIG_HOME`/`XDG_DATA_HOME`，断言实际状态目录 | `integration_ui_link` |
| R2-5 | Major | `src/record/recorder.hpp` | `stop()` 在 `Error` 状态下保持错误；`shutdown_recording()` 不再等待 `Inactive` | `test_record` 重复 STOP 用例 |
| R2-6 | Major | `src/mqtt/mqtt_client.hpp` | Paho 销毁移到后台线程；`retiring()` 门控重连，旧句柄销毁前保持 `WaitingRetire` | `integration_mqtt_client`、`integration_ui_link` |
| R2-7 | Minor | `docs/teleop-client-architecture.md` | 结果码 8 补充切换期间拒绝 `PUBLISH` 的语义 | 文档核对 |
| R2-8 | Minor | `docs/teleop-client-architecture.md` | 补充回滚恢复失败是尽力而为、日志关键字和重启前检查路径 | 文档核对 |
| R2-9 | Minor | `src/record/recorder.hpp` | 超长下行丢弃的状态检查与计数移入同一 `queue_mutex_` 临界区 | `test_record`；竞态为代码核对 |
| R2-10 | Minor | `tests/integration/test_ui_link.cpp` | 等待 `active && !session_dir.empty()` 后再注入 manifest 故障 | `integration_ui_link` |
| R2-11 | Minor | `src/mqtt/mqtt_client.hpp` | 改为逐主题订阅，只读单订阅的 `alt.qos`，不再按请求数量读无长度 `qosList` | `integration_mqtt_client` |
| R2-12 | Nitpick | `tests/unit/test_config.cpp` | 先创建新状态文件，再用缺失快照 restore 并断言删除 | `test_config` |

---

## 3. 未修复项（19 项）

> 以下全部是 **仅代码审查，未具体实测**。保留原因包括：属于性能/可观测性优化、协议契约还需产品确认、或当前不影响 B4 合并。后续处理时应先补复现或故障注入，再决定是否修改。

| ID | 问题 | 未修复原因 | 状态 |
|---|---|---|---|
| m3 | 会话目录用 `now_realtime_ns=0`，manifest 用当前时间 | Node 实际传非零；主要影响其他调用方/测试 | 仅代码审查，未具体实测 |
| m4 | Recorder snapshot 字段跨状态转换读取 | 窗口很窄，现有 UI 未观察到；需要一次同步快照重构 | 仅代码审查，未具体实测 |
| m5 | 完整空 zstd 被当作 truncated 成功返回 | 只影响异常文件诊断；需明确“空录制”语义 | 仅代码审查，未具体实测 |
| m6 | 每次队列唤醒都 flush，而非配置周期 | 性能和写放大问题，不影响正确性 | 仅代码审查，未具体实测 |
| m9 | record_dump 用时间戳 0 作为未初始化哨兵 | 仅影响工具在首条时间为 0 时的展示 | 仅代码审查，未具体实测 |
| m10 | UI 下行总从通道 10 开始，低通道可能饥饿 | 官方 85 msg/s 下概率低；需做公平性压力测试 | 仅代码审查，未具体实测 |
| m11 | 单槽覆盖未计入 `UiHealth.dropped_total` | 可观测性缺口，`drops_since_last` 已有计数 | 仅代码审查，未具体实测 |
| m12 | 空 `UiSetClientId` 返回 5 而不是 7 | 契约边界未定：空 payload 是非法请求还是空 ID | 仅代码审查，未具体实测 |
| m13 | 握手 deadline 检查晚于 Hello 处理 | 只在超过 2 s 的边界客户端上出现 | 仅代码审查，未具体实测 |
| m14 | UI 数据预算可能超一帧 | 预算是软上限，未造成协议错误 | 仅代码审查，未具体实测 |
| m15 | 切 ID 后 health 缓存仍可能带旧 `mqtt_connected` | 瞬态显示问题；clientID 已更新，连接状态下一轮刷新 | 仅代码审查，未具体实测 |
| m16 | 握手期间未知消息类型直接断连 | 与架构“未知类型跳过”不完全一致；需补宽容性测试 | 仅代码审查，未具体实测 |
| m17 | MQTT 回调上下文不释放 | 每次切 ID 泄漏一个小对象；进程生命周期内影响有限 | 仅代码审查，未具体实测 |
| m19 | MapClick 间隔无法配置 3000 ms | 超出 B4b 明示范围；需确认是否纳入配置 | 仅代码审查，未具体实测 |
| m22 | MQTT 测试把所有 broker 启动失败都跳过 | 测试质量问题；真实故障可能假通过 | 仅代码审查，未具体实测 |
| m23 | `recv_closed()` 把协议错误当成关闭 | 测试质量问题；可能掩盖协议 bug | 仅代码审查，未具体实测 |
| m24 | referee_sim 短时运行按 1 s 计算频率 | 只影响短时 `--check-rates` 工具判断 | 仅代码审查，未具体实测 |
| m25 | teleop_sim 慢读分支未先处理 POLLHUP | 只影响故障注入时清理延迟 | 仅代码审查，未具体实测 |
| N1 | MQTT 测试只验证期望 clientID，不验证 broker 侧实际 ID | 测试盲点；需要 broker 连接记录或管理接口 | 仅代码审查，未具体实测 |

---

## 4. 验证记录

在 `teleop-dev:24.04` 中执行：

```bash
cmake --build --preset dev -j 4
ctest --preset dev --output-on-failure
```

结果：`20/20` 通过；`scripts/sim-demo.sh --duration 5` 通过。

新增/加强的测试：

- `test_config`：错误类型、显式缺失配置、状态文件快照/恢复、缺失快照删除分支；
- `test_record`：连续两个录制会话的 manifest 会话计数、跨 64 KiB 输出边界、最终/周期 manifest 故障、重复 STOP 保持 Error；
- `test_ui_server`：拒绝普通文件路径、拒绝抢占活跃 UI socket；
- `integration_mqtt_client` / `integration_ui_link`：逐主题订阅、重连、clientID 切换、XDG 隔离、停录失败恢复原始状态文件。

另验证：

```bash
cmake -S . -B build/notools -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DTELEOP_BUILD_TOOLS=OFF \
  -DBUILD_TESTING=ON
```

配置成功，依赖 simulator 的集成测试被跳过。另手工验证 `teleop-sim --socket <普通文件>` 返回 2 且文件内容不变，`--socket <活跃 socket>` 同样拒绝。

### 未覆盖的验证

- 首轮 M5 旧 Paho 句柄竞态、M7 shutdown 时 pending 切换：代码路径已改，但没有构造对应的端到端故障场景；
- 首轮 M10/M11/M15/m1/m2 的 I/O 失败路径：没有做写盘/fsync/marker 专项故障注入；M13/M14 已用 manifest 临时路径故障覆盖；
- 第二轮 R2-2 的“rename 后目录 fsync 失败”和 R2-6 的主循环阻塞：代码已隔离错误/线程，但没有做目录 fsync 故障注入或主循环延迟测量；
- m20 非正常退出路径：没有注入 epoll 故障；M20 的普通文件/活跃 socket 路径已手工验证；
- 可选 19 项均未实测，原因见上表。

这些缺口应在后续故障注入/系统测试中补齐，不能把“已修复”理解为“所有异常路径均已实测”。
