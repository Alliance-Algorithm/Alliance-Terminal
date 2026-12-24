#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QUrl>

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);

    QQmlApplicationEngine engine;
    engine.load(QUrl::fromLocalFile(QStringLiteral(TERMINAL_GUI_SMOKE_QML)));
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }
    return app.exec();
}
