# Alliance-Terminal IPC 线格式规范（v2）

- **协议版本**：`2`
- **日期**：2026-12-25
- **适用链路**：
  - 控制链路（`control.sock`）：`rmcs_terminal_bridge`（Acceptor）↔ `terminal-node`（Connector）
  - 展示链路（`ui.sock`）：`terminal-node`（Acceptor）↔ `terminal-client`（Connector）（复用 32 字节帧头，消息号与能力位见 `src/uilink/ui_link.hpp`，消息体见 `proto/ui_link.proto`）

---

## 1. 传输层

- Socket 类型：`AF_UNIX` + `SOCK_SEQPACKET`（`SOCK_NONBLOCK | SOCK_CLOEXEC`），保留天然消息边界，无粘包/半包。
- 身份校验：连接建立后通过 `SO_PEERCRED` 读取对端 `pid/uid/gid`，不匹配白名单立即断开。
- 长度硬上限：单帧总长 `kMaxFrameBytes = 65536` 字节（32B 帧头 + 最大 65504B 消息体）；控制链路业务消息体上限 `kControlMaxBodyBytes = 512` 字节。
- 默认路径：`$XDG_STATE_HOME/alliance-terminal/run/rmcs/control.sock`（可由 `node.toml` 的 `ipc.socket_path` 运行期热修改）。

---

## 2. 32 字节大端帧头

全部多字节整数采用**网络字节序（大端）**：

| 偏移 | 长度 | 字段 | 说明 |
|---|---:|---|---|
| 0 | 2 | `magic` | 固定 ASCII `'A','T'`（`0x41 0x54`） |
| 2 | 1 | `proto_version` | 帧头版本，固定 `2` |
| 3 | 1 | `msg_type` | 消息类型号 |
| 4 | 2 | `flags` | 保留位：发送方置 `0`，接收方透传/忽略未知位 |
| 6 | 2 | `body_len` | 紧随其后的消息体字节数；接收端必须严格校验 `recv_len == 32 + body_len` |
| 8 | 8 | `session_id` | 发送方随机非零会话 ID；同一连接中变更视为协议错误 |
| 16 | 8 | `seq` | 发送方单调递增序号（从 1 起），用于缺包 `rx_gaps` 与乱序异常检测 |
| 24 | 8 | `t_mono_ns` | 发送方 `CLOCK_MONOTONIC` 纳秒时间戳（`int64` 按补码大端编码） |

---

## 3. 控制链路消息定义（`proto/ipc.proto`）

| `msg_type` | 方向 | 消息体 | 说明 |
|---:|---|---|---|
| `1` | Connector → Acceptor | `Hello` | `proto_version = 2`、`capabilities`、`client_version` |
| `2` | Acceptor → Connector | `HelloAck` | `proto_version = 2`、`capabilities`、`protocol_rev`（如 `"2027-V1.0.0"`） |
| `3` | Acceptor → Connector | `UpData` | `channel = 2`（`CustomControl`）、`t_src_ns`、原始 protobuf `payload` |
| `4` | Connector → Acceptor | `DownData` | `channel = 26`（`CustomByteBlock`）、`t_recv_ns`、原始 protobuf `payload` |
| `6` | Acceptor → Connector | `Health` | `state` 位图、`load_pct`（约 1 Hz，超时 3 s 判失联） |

### 能力位（`capabilities`）
- `bit 0`（`1 << 0`）：`kCapUpData`
- `bit 1`（`1 << 1`）：`kCapDownData`
- `bit 2`（`1 << 2`）：`kCapHealth`

---

## 4. 相对 v0（v1 协议）的变更清单（同步 `rmcs_terminal_bridge` 对照）

1. 帧头 `magic` 由 `'T','L'`（`0x54 0x4C`）升级为 `'A','T'`（`0x41 0x54`）。
2. 帧头 `kFrameVersion` 与握手 `kControlProtoVersion` 均由 `1` 升级为 `2`。
3. `UpData.channel` 与 `DownData.channel` 与 `proto/topics.inc` 官方编号统一：
   - `CustomControl`：`1 → 2`
   - `CustomByteBlock`：`2 → 26`
4. C++ 库路径与命名空间由 `teleop_ipc` / `teleop::link` 更名为 `terminal_ipc` / `terminal::link`。
5. 默认控制 socket 路径由 `~/.local/state/teleop/run/rmcs/control.sock` 更名为 `~/.local/state/alliance-terminal/run/rmcs/control.sock`。
