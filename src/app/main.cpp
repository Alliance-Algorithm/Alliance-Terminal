#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <QApplication>
#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFileInfo>
#include <QIcon>
#include <QMessageBox>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QString>
#include <QTimer>
#include <QUrl>

#include "app/app_paths.hpp"
#include "app/service_controller.hpp"
#include "app/single_instance.hpp"
#include "app/tray_controller.hpp"
#include "core/clock.hpp"
#include "core/log.hpp"
#include "ui/app_bridge.hpp"
#include "uilink/ui_client.hpp"

#ifndef TELEOP_CLIENT_VERSION
# define TELEOP_CLIENT_VERSION "0.1.0"
#endif

#ifndef TELEOP_UI_DIR
# define TELEOP_UI_DIR ""
#endif

#ifndef TELEOP_SYSTEM_UI_DIR
# define TELEOP_SYSTEM_UI_DIR ""
#endif

namespace {

namespace app = teleop::app;
namespace core = teleop::core;
namespace ui = teleop::ui;

int finish(int code) {
    core::shutdown_logging();
    return code;
}

void show_error(const QString& title, const QString& text) {
    (void)QMessageBox::critical(nullptr, title, text);
}

} // namespace

int main(int argc, char** argv) {
    if (!core::init_logging(core::LogLevel::Info)) {
        std::fprintf(stderr, "log init failed\n");
        return 1;
    }

    if (!qEnvironmentVariableIsSet("QSG_RHI_BACKEND")) {
        qputenv("QSG_RHI_BACKEND", "opengl");
    }

    QApplication qt_app(argc, argv);
    qt_app.setApplicationName(QStringLiteral("teleop-client"));
    qt_app.setApplicationVersion(QStringLiteral(TELEOP_CLIENT_VERSION));
    qt_app.setOrganizationName(QStringLiteral("Alliance"));
    qt_app.setDesktopFileName(QStringLiteral("teleop-client"));
    qt_app.setWindowIcon(QIcon(QStringLiteral(":/teleop-client.png")));
    qt_app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Alliance Terminal desktop client"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption ui_socket_option(
        QStringLiteral("ui-socket"), QStringLiteral("通信进程的 ui.sock 路径"),
        QStringLiteral("path"));
    QCommandLineOption ui_dir_option(
        QStringLiteral("ui-dir"), QStringLiteral("外部 QML 目录"), QStringLiteral("path"));
    QCommandLineOption log_level_option(
        QStringLiteral("log-level"), QStringLiteral("debug / info / warn / error"),
        QStringLiteral("level"));
    QCommandLineOption smoke_option(
        QStringLiteral("smoke"), QStringLiteral("加载 QML 后立即退出，用于自动化测试"));
    parser.addOption(ui_socket_option);
    parser.addOption(ui_dir_option);
    parser.addOption(log_level_option);
    parser.addOption(smoke_option);
    parser.process(qt_app);

    if (parser.isSet(log_level_option)) {
        const auto level = core::parse_log_level(parser.value(log_level_option).toStdString());
        if (!level) {
            core::log_error(core::kLogConfig, "invalid log level");
            return finish(2);
        }
        core::set_log_level(*level);
    }

    const bool smoke = parser.isSet(smoke_option);
    const app::FrontendPaths paths =
        app::default_frontend_paths(TELEOP_UI_DIR, TELEOP_SYSTEM_UI_DIR);
    const std::string ui_socket = parser.isSet(ui_socket_option)
                                    ? parser.value(ui_socket_option).toStdString()
                                    : paths.ui_socket;
    std::string ui_dir_override;
    if (parser.isSet(ui_dir_option)) {
        ui_dir_override = parser.value(ui_dir_option).toStdString();
    }
    const std::string ui_dir = app::resolve_ui_dir(paths, ui_dir_override);
    if (!app::has_ui(ui_dir)) {
        const QString detail =
            QStringLiteral("找不到前端 QML：%1/main.qml").arg(QString::fromStdString(ui_dir));
        core::log_error(core::kLogConfig, "ui dir invalid path={}", ui_dir);
        if (!smoke) {
            show_error(QStringLiteral("Alliance Terminal"), detail);
        }
        return finish(1);
    }
    const QString ui_dir_absolute = QFileInfo(QString::fromStdString(ui_dir)).absoluteFilePath();

    app::SingleInstance single_instance(
        QString::fromStdString(paths.lock_file), QString::fromStdString(paths.wake_socket));
    QString single_error;
    const auto acquired = single_instance.acquire(single_error);
    if (acquired == app::SingleInstance::AcquireResult::AlreadyRunning) {
        core::log_info(core::kLogUi, "another instance is already running");
        return finish(0);
    }
    if (acquired == app::SingleInstance::AcquireResult::Error) {
        core::log_error(
            core::kLogUi, "single instance failed reason={}", single_error.toStdString());
        if (!smoke) {
            show_error(QStringLiteral("Alliance Terminal"), single_error);
        }
        return finish(1);
    }

    ui::UiClientConfig client_config{};
    client_config.socket_path = ui_socket;
    client_config.ui_version = std::string{"teleop-client/"} + TELEOP_CLIENT_VERSION;
    ui::AppBridge bridge(
        std::move(client_config), ui_dir_absolute, QStringLiteral(TELEOP_CLIENT_VERSION));

    app::ServiceController service;
    std::unique_ptr<app::TrayController> tray;
    if (!smoke) {
        tray = std::make_unique<app::TrayController>(bridge, service);
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("app"), &bridge);
    engine.load(QUrl::fromLocalFile(ui_dir_absolute + QStringLiteral("/main.qml")));
    if (engine.rootObjects().isEmpty()) {
        core::log_error(core::kLogUi, "qml load failed path={}", ui_dir_absolute.toStdString());
        if (!smoke) {
            show_error(
                QStringLiteral("Alliance Terminal"),
                QStringLiteral("前端 QML 加载失败：%1/main.qml").arg(ui_dir_absolute));
        }
        return finish(1);
    }
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (window == nullptr) {
        core::log_error(core::kLogUi, "qml root is not a window");
        return finish(1);
    }
    bridge.attach_main_window(window);

    QObject::connect(
        &single_instance, &app::SingleInstance::showRequested, &bridge,
        &ui::AppBridge::showMainWindow);
    if (tray != nullptr) {
        QObject::connect(
            tray.get(), &app::TrayController::quitRequested, &qt_app, [&qt_app] { qt_app.quit(); });
    }

    if (smoke) {
        QObject::connect(
            window, &QQuickWindow::afterRendering, &qt_app, [&qt_app] { qt_app.quit(); },
            Qt::QueuedConnection);
        QTimer::singleShot(5000, &qt_app, [&qt_app] { qt_app.quit(); });
    } else {
        QTimer::singleShot(200, &qt_app, [&qt_app, &bridge, &service] {
            const auto state = bridge.linkState();
            if (state == QStringLiteral("active") || state == QStringLiteral("fatal")) {
                return;
            }
            if (state == QStringLiteral("disconnected")) {
                service.start([&bridge](bool ok, const QString& error) {
                    if (!ok) {
                        core::log_error(
                            core::kLogUi, "start teleop-node failed reason={}",
                            error.toStdString());
                        bridge.setRuntimeMessage(
                            QStringLiteral("无法启动 teleop-node：%1").arg(error));
                    }
                });
            }
            QTimer::singleShot(2000, &qt_app, [&bridge] {
                if (bridge.linkState() != QStringLiteral("active")
                    && bridge.runtimeMessage().isEmpty()) {
                    bridge.setRuntimeMessage(QStringLiteral(
                        "teleop-node 未在 2 秒内就绪；请检查 systemctl --user status teleop-node"));
                }
            });
        });
    }

    const int result = qt_app.exec();
    return finish(result);
}
