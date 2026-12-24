# Alliance-Terminal

RoboMaster 自定义客户端与通信守护进程（Linux / C++20 / Qt6 QML）。

## 项目文档

- 需求与重构规划：[docs/refactor-plan.md](docs/refactor-plan.md)
- 技术架构与方案：[docs/architecture-design.md](docs/architecture-design.md)
- v1 施工计划：[docs/v1-implementation-plan.md](docs/v1-implementation-plan.md)

## 快速开始（Ubuntu 24.04 开发容器）

```bash
# 1. 构建开发镜像（默认 Ubuntu 24.04）
./docker/build.sh dev

# 2. 进入带 GUI 支持的开发容器（可加 --host-rmcs 挂载宿主机 RMCS 控制 socket 目录）
./docker/dev-shell.sh --gui

# 3. 在容器内配置、编译与测试
cmake --preset dev
cmake --build --preset dev
ctest --preset dev

# 4. 验证容器 GUI 显示转发
./scripts/gui-smoke.sh
```

## 目录概览

- `proto/`：官方协议与内部 IPC/UI/录制 protobuf 定义（M1）
- `libs/rm_proto/`：官方协议 topic 注册表与编解码库（M1）
- `libs/terminal_ipc/`：本地 UDS `SOCK_SEQPACKET` 帧与会话库（M1）
- `src/core/`：配置、日志、时钟、错误码与路径工具（M1）
- `src/node/`：`terminal-node` 通信与后台录制守护进程
- `src/client/`：`terminal-client` Qt6/QML 桌面前端
- `src/cards/`：内置标准 QML 卡片（与第三方 Mod 同契约）
- `src/maps/`：按赛季组织的只读战术地图包
- `mods/examples/`：官方示例第三方 Mod 卡片
- `tools/`：离线模拟器与诊断工具（`gui-smoke` 等）
- `packaging/`：`systemd --user` 单元、桌面入口与配置模板
- `docker/`：Ubuntu 24.04 多阶段开发/CI 镜像与启动脚本
