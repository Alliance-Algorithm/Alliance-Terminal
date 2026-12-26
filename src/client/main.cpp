#include <csignal>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFont>
#include <QFontDatabase>
#include <QIcon>
#include <QMessageBox>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <QUrl>

#include "core/log.hpp"
#include "ui/app_controller.hpp"
#include "ui/client_paths.hpp"
#include "ui/layout/layout_controller.hpp"
#include "ui/shell/node_supervisor.hpp"
#include "ui/shell/single_instance.hpp"
#include "ui/shell/tray_controller.hpp"
#include "ui/video/video_surface_controller.hpp"

#ifndef TERMINAL_CLIENT_VERSION
# define TERMINAL_CLIENT_VERSION "1.0.0"
#endif

namespace {

int g_signal_pipe[2]{-1, -1};

void posix_signal_handler(int signo) {
    if (g_signal_pipe[1] >= 0) {
        const auto byte = static_cast<char>(signo & 0xFF);
        const auto ignored = ::write(g_signal_pipe[1], &byte, 1);
        (void)ignored;
    }
}

void install_signal_handlers(QCoreApplication& app) {
    if (::pipe2(g_signal_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        return;
    }
    auto* notifier = new QSocketNotifier(g_signal_pipe[0], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [&app](int fd) {
        char buf[16];
        while (::read(fd, buf, sizeof(buf)) > 0) {}
        app.quit();
    });
    struct sigaction sa {};
    sa.sa_handler = &posix_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    (void)::sigaction(SIGINT, &sa, nullptr);
    (void)::sigaction(SIGTERM, &sa, nullptr);
}

void close_signal_pipe() {
    if (g_signal_pipe[0] >= 0) {
        ::close(g_signal_pipe[0]);
        g_signal_pipe[0] = -1;
    }
    if (g_signal_pipe[1] >= 0) {
        ::close(g_signal_pipe[1]);
        g_signal_pipe[1] = -1;
    }
}

int finish(int code) {
    close_signal_pipe();
    terminal::core::shutdown_logging();
    return code;
}

void show_error(const QString& title, const QString& text) {
    (void)QMessageBox::critical(nullptr, title, text);
}

void configure_application_font(QApplication& app) {
    const QStringList installed = QFontDatabase::families();
    static const QStringList kPreferredSans = {
        QStringLiteral("Inter"),           QStringLiteral("Ubuntu Sans"),
        QStringLiteral("Ubuntu"),          QStringLiteral("IBM Plex Sans"),
        QStringLiteral("Liberation Sans"), QStringLiteral("Noto Sans"),
        QStringLiteral("DejaVu Sans"),
    };
    QStringList chain;
    for (const auto& family : kPreferredSans) {
        if (installed.contains(family)) {
            chain.append(family);
            break;
        }
    }
    if (installed.contains(QStringLiteral("Noto Sans CJK SC"))) {
        chain.append(QStringLiteral("Noto Sans CJK SC"));
    }
    if (!chain.isEmpty()) {
        QFont font = app.font();
        font.setFamilies(chain);
        font.setPixelSize(13);
        app.setFont(font);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (!terminal::core::init_logging(terminal::core::LogLevel::Info)) {
        std::fprintf(stderr, "terminal-client: log init failed\n");
        return 1;
    }

    if (!qEnvironmentVariableIsSet("QSG_RHI_BACKEND")) {
        qputenv("QSG_RHI_BACKEND", "opengl");
    }

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QApplication app(argc, argv);
    configure_application_font(app);
    install_signal_handlers(app);
    app.setApplicationName(QStringLiteral("terminal-client"));
    app.setApplicationVersion(QStringLiteral(TERMINAL_CLIENT_VERSION));
    app.setOrganizationName(QStringLiteral("Alliance"));
    app.setDesktopFileName(QStringLiteral("alliance-terminal"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/alliance-terminal.png")));
    app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Alliance-Terminal desktop client"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption smoke_option(
        QStringLiteral("smoke"), QStringLiteral("Load full QML UI and exit cleanly"));
    QCommandLineOption canvas_option(
        QStringLiteral("canvas"), QStringLiteral("Override initial canvas mode (grid / hud)"),
        QStringLiteral("mode"));
    QCommandLineOption ui_sock_option(
        QStringLiteral("ui-socket"), QStringLiteral("Path to terminal-node ui.sock"),
        QStringLiteral("path"));
    QCommandLineOption video_sock_option(
        QStringLiteral("video-socket"), QStringLiteral("Path to terminal-node video.sock"),
        QStringLiteral("path"));
    QCommandLineOption node_bin_option(
        QStringLiteral("node-bin"),
        QStringLiteral("Override path to terminal-node executable for Tier-3 fallback"),
        QStringLiteral("path"));
    QCommandLineOption config_option(
        QStringLiteral("config"),
        QStringLiteral("Pass --config <path> when spawning Tier-3 terminal-node"),
        QStringLiteral("path"));
    QCommandLineOption sw_decode_option(
        QStringLiteral("sw-decode"), QStringLiteral("Force software HEVC decoding"));
    QCommandLineOption no_autostart_option(
        QStringLiteral("no-autostart"),
        QStringLiteral("Disable automatic Tier-2/Tier-3 terminal-node startup"));
    QCommandLineOption log_level_option(
        QStringLiteral("log-level"), QStringLiteral("debug / info / warn / error"),
        QStringLiteral("level"));

    parser.addOption(smoke_option);
    parser.addOption(canvas_option);
    parser.addOption(ui_sock_option);
    parser.addOption(video_sock_option);
    parser.addOption(node_bin_option);
    parser.addOption(config_option);
    parser.addOption(sw_decode_option);
    parser.addOption(no_autostart_option);
    parser.addOption(log_level_option);
    parser.process(app);

    if (parser.isSet(log_level_option)) {
        const auto level =
            terminal::core::parse_log_level(parser.value(log_level_option).toStdString());
        if (!level.has_value()) {
            terminal::core::log_error(terminal::core::kLogConfig, "invalid log level");
            return finish(2);
        }
        terminal::core::set_log_level(*level);
    }

    const bool smoke = parser.isSet(smoke_option);
    const auto paths = terminal::ui::default_client_paths();
    const bool socket_override = parser.isSet(ui_sock_option) || parser.isSet(video_sock_option);
    const std::string ui_sock =
        parser.isSet(ui_sock_option) ? parser.value(ui_sock_option).toStdString() : paths.ui_socket;
    const std::string video_sock = parser.isSet(video_sock_option)
                                     ? parser.value(video_sock_option).toStdString()
                                     : paths.video_socket;
    const bool prefer_vaapi = !parser.isSet(sw_decode_option);

    std::unique_ptr<terminal::ui::SingleInstance> single_instance;
    if (!smoke) {
        single_instance = std::make_unique<terminal::ui::SingleInstance>(
            QString::fromStdString(paths.lock_file), QString::fromStdString(paths.wake_socket));
        QString single_error;
        const auto acquired = single_instance->acquire(single_error);
        if (acquired == terminal::ui::SingleInstance::AcquireResult::AlreadyRunning) {
            terminal::core::log_info(terminal::core::kLogUi, "another instance is already running");
            return finish(0);
        }
        if (acquired == terminal::ui::SingleInstance::AcquireResult::Error) {
            terminal::core::log_error(
                terminal::core::kLogUi, "single instance failed reason={}",
                single_error.toStdString());
            show_error(QStringLiteral("Alliance-Terminal"), single_error);
            return finish(1);
        }
    }

    terminal::ui::NodeSupervisorConfig sup_cfg{};
    sup_cfg.ui_socket = ui_sock;
    sup_cfg.video_socket = video_sock;
    sup_cfg.explicit_node_bin =
        parser.isSet(node_bin_option) ? parser.value(node_bin_option).toStdString() : std::string{};
    sup_cfg.client_exe_dir = QCoreApplication::applicationDirPath().toStdString();
    sup_cfg.config_file =
        parser.isSet(config_option) ? parser.value(config_option).toStdString() : std::string{};
    sup_cfg.autostart_enabled = !smoke && !parser.isSet(no_autostart_option);
    sup_cfg.forward_socket_args = socket_override;
    terminal::ui::NodeSupervisor supervisor(std::move(sup_cfg));

    terminal::ui::UiClientConfig ui_cfg{};
    ui_cfg.socket_path = ui_sock;
    ui_cfg.ui_version = std::string{"terminal-client/"} + TERMINAL_CLIENT_VERSION;
    terminal::ui::AppController app_controller(
        std::move(ui_cfg), video_sock, paths.mods_dir, QStringLiteral(TERMINAL_CLIENT_VERSION),
        &supervisor);

    terminal::ui::video::VideoSurfaceController video_controller(video_sock, prefer_vaapi);

    // 冒烟测试不读写用户真实配置文件，使用空路径仅在内存中验证完整 QML 树。
    terminal::ui::layout::LayoutController layout_controller(
        smoke ? std::string{} : paths.client_config_file,
        smoke ? std::string{} : paths.layout_file);
    if (parser.isSet(canvas_option)) {
        layout_controller.setCanvasMode(parser.value(canvas_option));
    }

    video_controller.setRotationDeg(layout_controller.videoRotationDeg());
    QObject::connect(
        &layout_controller, &terminal::ui::layout::LayoutController::preferencesChanged,
        &video_controller, [&layout_controller, &video_controller, &app_controller]() {
            video_controller.setRotationDeg(layout_controller.videoRotationDeg());
            app_controller.apply_window_mode(layout_controller.windowMode());
        });

    std::unique_ptr<terminal::ui::TrayController> tray;
    if (!smoke) {
        tray = std::make_unique<terminal::ui::TrayController>(app_controller, supervisor);
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("app"), &app_controller);
    engine.rootContext()->setContextProperty(QStringLiteral("videoController"), &video_controller);
    engine.rootContext()->setContextProperty(
        QStringLiteral("layoutController"), &layout_controller);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        terminal::core::log_error(terminal::core::kLogUi, "failed to load qrc:/Main.qml");
        if (!smoke) {
            show_error(QStringLiteral("Alliance-Terminal"), QStringLiteral("前端 QML 加载失败"));
        }
        return finish(1);
    }

    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (window == nullptr) {
        terminal::core::log_error(terminal::core::kLogUi, "qml root is not a QQuickWindow");
        return finish(1);
    }
    app_controller.attach_main_window(window);
    if (!smoke) {
        app_controller.apply_window_mode(layout_controller.windowMode());
    }

    if (single_instance != nullptr) {
        QObject::connect(
            single_instance.get(), &terminal::ui::SingleInstance::showRequested, &app_controller,
            &terminal::ui::AppController::showMainWindow);
    }
    if (tray != nullptr) {
        QObject::connect(tray.get(), &terminal::ui::TrayController::quitRequested, &app, [&app]() {
            app.quit();
        });
    }

    if (smoke) {
        std::printf("terminal-client %s smoke ok\n", TERMINAL_CLIENT_VERSION);
        QObject::connect(
            window, &QQuickWindow::afterRendering, &app, [&app]() { app.quit(); },
            Qt::QueuedConnection);
        QTimer::singleShot(1500, &app, [&app]() { app.quit(); });
    } else {
        video_controller.start();
        QTimer::singleShot(0, &app, [&supervisor, &app_controller]() {
            supervisor.start_supervision(app_controller.link_active());
        });
    }

    const int rc = app.exec();
    video_controller.stop();
    return finish(rc);
}
