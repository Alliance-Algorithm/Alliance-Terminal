#pragma once

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QString>

#include <sys/file.h>
#include <sys/stat.h>

namespace terminal::ui {

// flock 保证单实例；QLocalServer 负责把第二次启动转为唤回已有主窗口。
class SingleInstance final : public QObject {
    Q_OBJECT

public:
    enum class AcquireResult : std::uint8_t {
        Primary,
        AlreadyRunning,
        Error,
    };

    SingleInstance(QString lock_path, QString socket_path, QObject* parent = nullptr)
        : QObject(parent)
        , lock_path_{std::move(lock_path)}
        , socket_path_{std::move(socket_path)} {}

    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;
    SingleInstance(SingleInstance&&) = delete;
    SingleInstance& operator=(SingleInstance&&) = delete;

    [[nodiscard]] bool primary() const noexcept { return primary_; }

    AcquireResult acquire(QString& error) {
        const QString lock_dir = QFileInfo(lock_path_).absolutePath();
        if (!QDir().mkpath(lock_dir)) {
            error = tr("无法创建状态目录：%1").arg(lock_dir);
            return AcquireResult::Error;
        }
        const QString socket_dir = QFileInfo(socket_path_).absolutePath();
        if (!QDir().mkpath(socket_dir)) {
            error = tr("无法创建 socket 目录：%1").arg(socket_dir);
            return AcquireResult::Error;
        }
        (void)::chmod(QFile::encodeName(socket_dir).constData(), 0700);

        lock_file_.setFileName(lock_path_);
        if (!lock_file_.open(QIODevice::ReadWrite)) {
            error = tr("无法打开单实例锁：%1").arg(lock_file_.errorString());
            return AcquireResult::Error;
        }
        lock_file_.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        if (::flock(static_cast<int>(lock_file_.handle()), LOCK_EX | LOCK_NB) != 0) {
            const int saved = errno;
            lock_file_.close();
            if (saved != EWOULDBLOCK) {
                error = tr("flock 失败：%1").arg(QString::fromLocal8Bit(std::strerror(saved)));
                return AcquireResult::Error;
            }
            if (!notify_primary()) {
                error = tr("已有实例在运行，但无法唤回它的窗口");
                return AcquireResult::Error;
            }
            return AcquireResult::AlreadyRunning;
        }

        QLocalServer::removeServer(socket_path_);
        server_.setSocketOptions(QLocalServer::UserAccessOption);
        connect(&server_, &QLocalServer::newConnection, this, &SingleInstance::on_new_connection);
        if (!server_.listen(socket_path_)) {
            error = tr("无法监听唤回 socket：%1").arg(server_.errorString());
            lock_file_.close();
            return AcquireResult::Error;
        }
        primary_ = true;
        return AcquireResult::Primary;
    }

signals:
    void showRequested();

private:
    bool notify_primary() {
        QLocalSocket socket;
        bool connected = false;
        for (int attempt = 0; attempt < 5; ++attempt) {
            socket.connectToServer(socket_path_);
            if (socket.waitForConnected(100)) {
                connected = true;
                break;
            }
            socket.abort();
        }
        if (!connected) {
            return false;
        }
        const auto written = socket.write("show\n");
        if (written <= 0) {
            socket.disconnectFromServer();
            return false;
        }
        socket.flush();
        (void)socket.waitForBytesWritten(200);
        socket.disconnectFromServer();
        return true;
    }

    void on_new_connection() {
        while (server_.hasPendingConnections()) {
            auto* socket = server_.nextPendingConnection();
            if (socket == nullptr) {
                continue;
            }
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            if (socket->bytesAvailable() == 0) {
                (void)socket->waitForReadyRead(200);
            }
            const auto data = socket->readAll();
            if (data.contains("show")) {
                emit showRequested();
            }
            socket->disconnectFromServer();
        }
    }

    QString lock_path_;
    QString socket_path_;
    QFile lock_file_;
    QLocalServer server_;
    bool primary_{false};
};

} // namespace terminal::ui
