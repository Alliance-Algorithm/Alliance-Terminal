#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>

#include "ui/app_controller.hpp"
#include "ui/shell/node_supervisor.hpp"

namespace {

std::string g_node_bin;

bool wait_until(int timeout_ms, const std::function<bool()>& pred) {
    if (pred()) {
        return true;
    }
    QEventLoop loop;
    QTimer poll_timer;
    QTimer deadline;
    poll_timer.setInterval(20);
    deadline.setSingleShot(true);
    QObject::connect(&poll_timer, &QTimer::timeout, &loop, [&]() {
        if (pred()) {
            loop.quit();
        }
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll_timer.start();
    deadline.start(timeout_ms);
    loop.exec();
    return pred();
}

TEST(ClientAutostart, Tier3SpawnsChildNodeHandshakesUpdatesConfigAndShutsDownCleanly) {
    ASSERT_FALSE(g_node_bin.empty());

    const auto tmp =
        std::filesystem::temp_directory_path() / ("at_tier3_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(tmp);
    const auto run_dir = tmp / "run";
    const auto cfg_dir = tmp / "cfg";
    const auto sess_dir = tmp / "sessions";
    std::filesystem::create_directories(run_dir);
    std::filesystem::create_directories(cfg_dir);
    std::filesystem::create_directories(sess_dir);

    // 隔离环境，确保无论宿主机还是容器都不命中宿主机 systemd --user。
    ::setenv("XDG_RUNTIME_DIR", (tmp / "xdg_runtime").c_str(), 1);
    ::unsetenv("DBUS_SESSION_BUS_ADDRESS");

    const std::string ui_sock = (run_dir / "ui.sock").string();
    const std::string video_sock = (run_dir / "video.sock").string();
    const std::string control_sock = (run_dir / "control.sock").string();
    const std::string node_toml = (cfg_dir / "node.toml").string();

    {
        std::ofstream out{node_toml};
        out << "[ipc]\n"
            << "socket_path = \"" << control_sock << "\"\n"
            << "[mqtt]\n"
            << "broker = \"tcp://127.0.0.1:1883\"\n"
            << "client_id = \"1\"\n"
            << "[video]\n"
            << "udp_port = 13334\n"
            << "socket_path = \"" << video_sock << "\"\n"
            << "[record]\n"
            << "session_root = \"" << sess_dir.string() << "\"\n"
            << "mode = \"ui\"\n"
            << "[ui]\n"
            << "socket_path = \"" << ui_sock << "\"\n";
    }

    terminal::ui::NodeSupervisorConfig sup_cfg{};
    sup_cfg.ui_socket = ui_sock;
    sup_cfg.video_socket = video_sock;
    sup_cfg.explicit_node_bin = g_node_bin;
    sup_cfg.config_file = node_toml;
    sup_cfg.autostart_enabled = true;
    sup_cfg.forward_socket_args = true;
    sup_cfg.direct_probe_ms = 80;

    terminal::ui::NodeSupervisor supervisor(std::move(sup_cfg));

    terminal::ui::UiClientConfig ui_cfg{};
    ui_cfg.socket_path = ui_sock;
    terminal::ui::AppController app_ctrl(
        std::move(ui_cfg), video_sock, (tmp / "mods").string(), QStringLiteral("1.0.0"),
        &supervisor);

    supervisor.start_supervision(app_ctrl.link_active());

    ASSERT_TRUE(wait_until(8'000, [&]() { return app_ctrl.link_active(); }))
        << "linkState=" << app_ctrl.linkState().toStdString()
        << " supervisor=" << supervisor.ownership_name().toStdString()
        << " msg=" << supervisor.status_message().toStdString();

    EXPECT_EQ(supervisor.ownership(), terminal::ui::NodeSupervisor::Ownership::ChildProcess);
    const qint64 pid = supervisor.child_pid();
    ASSERT_GT(pid, 0);
    EXPECT_EQ(app_ctrl.clientId(), QStringLiteral("1"));
    EXPECT_TRUE(app_ctrl.isRedPerspective());

    // 运行期通过前端热修改 ClientID -> 103（蓝方），验证原子生效与视角切换。
    app_ctrl.requestClientId(QStringLiteral("103"));
    ASSERT_TRUE(wait_until(
        5'000,
        [&]() {
            return !app_ctrl.configPending() && app_ctrl.clientId() == QStringLiteral("103");
        }))
        << "configStatus=" << app_ctrl.configStatus().toStdString();
    EXPECT_FALSE(app_ctrl.configStatusError());
    EXPECT_FALSE(app_ctrl.isRedPerspective());

    // 优雅停服退出：子进程应在 5 秒内 cleanly 退出且无残留 PID。
    bool shutdown_done = false;
    bool shutdown_ok = false;
    supervisor.shutdown_for_quit([&](bool ok, const QString&) {
        shutdown_ok = ok;
        shutdown_done = true;
    });
    ASSERT_TRUE(wait_until(6'000, [&]() { return shutdown_done; }));
    EXPECT_TRUE(shutdown_ok);
    EXPECT_EQ(supervisor.child_pid(), 0);
    EXPECT_NE(::kill(static_cast<pid_t>(pid), 0), 0);

    std::filesystem::remove_all(tmp);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <terminal-node-bin>\n", argv[0]);
        return 2;
    }
    g_node_bin = argv[1];
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
