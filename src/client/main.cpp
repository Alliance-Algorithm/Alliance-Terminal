#include <cstdio>

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>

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
        QStringLiteral("Alliance-Terminal desktop client (M0 skeleton)"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption smoke_option(
        QStringLiteral("smoke"), QStringLiteral("Initialize Qt and exit immediately"));
    parser.addOption(smoke_option);
    parser.process(app);

    if (parser.isSet(smoke_option)) {
        std::printf("terminal-client %s smoke ok\n", TERMINAL_CLIENT_VERSION);
        return 0;
    }

    std::printf("terminal-client %s (M0 skeleton ready)\n", TERMINAL_CLIENT_VERSION);
    return 0;
}
