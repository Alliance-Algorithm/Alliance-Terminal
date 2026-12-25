#include <cstdio>
#include <string>

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QString>
#include <QUrl>

#include "core/config.hpp"
#include "ui/video/video_surface_controller.hpp"

#ifndef TERMINAL_CLIENT_VERSION
# define TERMINAL_CLIENT_VERSION "1.0.0"
#endif

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("terminal-client"));
    app.setApplicationVersion(QStringLiteral(TERMINAL_CLIENT_VERSION));
    app.setOrganizationName(QStringLiteral("Alliance"));
    app.setDesktopFileName(QStringLiteral("alliance-terminal"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Alliance-Terminal desktop client (M2 video preview)"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption smoke_option(
        QStringLiteral("smoke"), QStringLiteral("Initialize Qt and exit immediately"));
    QCommandLineOption video_sock_option(
        QStringLiteral("video-socket"), QStringLiteral("Path to terminal-node video.sock"),
        QStringLiteral("path"));
    QCommandLineOption ui_sock_option(
        QStringLiteral("ui-socket"), QStringLiteral("Path to terminal-node ui.sock"),
        QStringLiteral("path"));
    QCommandLineOption sw_decode_option(
        QStringLiteral("sw-decode"), QStringLiteral("Force software HEVC decoding"));

    parser.addOption(smoke_option);
    parser.addOption(video_sock_option);
    parser.addOption(ui_sock_option);
    parser.addOption(sw_decode_option);
    parser.process(app);

    if (parser.isSet(smoke_option)) {
        std::printf("terminal-client %s smoke ok\n", TERMINAL_CLIENT_VERSION);
        return 0;
    }

    const auto defaults = terminal::core::default_paths();
    const std::string video_sock = parser.isSet(video_sock_option)
                                     ? parser.value(video_sock_option).toStdString()
                                     : defaults.video_socket;
    const std::string ui_sock = parser.isSet(ui_sock_option)
                                  ? parser.value(ui_sock_option).toStdString()
                                  : defaults.ui_socket;
    const bool prefer_vaapi = !parser.isSet(sw_decode_option);

    terminal::ui::video::VideoSurfaceController controller(video_sock, ui_sock, prefer_vaapi);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("videoController"), &controller);
    engine.load(QUrl(QStringLiteral("qrc:/M2Preview.qml")));
    if (engine.rootObjects().isEmpty()) {
        std::fprintf(stderr, "terminal-client: failed to load M2Preview.qml\n");
        return 1;
    }

    controller.start();
    const int rc = app.exec();
    controller.stop();
    return rc;
}
