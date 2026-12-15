#pragma once

#include <cstdint>
#include <functional>
#include <utility>

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace teleop::app {

// 只负责下发 systemctl 命令；服务是否在线以 ui.sock 握手状态为准。
class ServiceController final : public QObject {
    Q_OBJECT

public:
    enum class Action : std::uint8_t {
        Start,
        Stop,
        Restart,
    };

    using Callback = std::function<void(bool ok, const QString& error)>;

    explicit ServiceController(QObject* parent = nullptr)
        : QObject(parent) {
        process_.setProcessChannelMode(QProcess::SeparateChannels);
        connect(
            &process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            &ServiceController::on_finished);
        connect(&process_, &QProcess::errorOccurred, this, &ServiceController::on_error);
        connect(&timer_, &QTimer::timeout, this, &ServiceController::on_timeout);
        timer_.setSingleShot(true);
    }

    ServiceController(const ServiceController&) = delete;
    ServiceController& operator=(const ServiceController&) = delete;
    ServiceController(ServiceController&&) = delete;
    ServiceController& operator=(ServiceController&&) = delete;

    [[nodiscard]] bool busy() const noexcept { return busy_; }

    void start(Callback callback = {}) {
        run(Action::Start, {"--user", "--no-pager", "start", "teleop-node"}, 8'000,
            std::move(callback));
    }

    void stop(Callback callback = {}) {
        run(Action::Stop, {"--user", "--no-pager", "stop", "teleop-node"}, 15'000,
            std::move(callback));
    }

    void restart(Callback callback = {}) {
        run(Action::Restart, {"--user", "--no-pager", "restart", "teleop-node"}, 16'000,
            std::move(callback));
    }

signals:
    void finished(Action action, bool ok, QString error);

private:
    void run(Action action, QStringList arguments, int timeout_ms, Callback callback) {
        if (busy_) {
            if (callback) {
                callback(false, tr("systemctl busy"));
            }
            return;
        }
        busy_ = true;
        timed_out_ = false;
        action_ = action;
        callback_ = std::move(callback);
        process_.setProgram(QStringLiteral("systemctl"));
        process_.setArguments(arguments);
        process_.start();
        timer_.start(timeout_ms);
    }

    void on_finished(int exit_code, QProcess::ExitStatus exit_status) {
        if (!busy_) {
            return;
        }
        timer_.stop();
        const bool ok = exit_status == QProcess::NormalExit && exit_code == 0 && !timed_out_;
        if (ok) {
            finish(true, {});
            return;
        }
        QString detail = QString::fromLocal8Bit(process_.readAllStandardError()).trimmed();
        if (detail.isEmpty()) {
            detail = QString::fromLocal8Bit(process_.readAllStandardOutput()).trimmed();
        }
        if (timed_out_) {
            detail = tr("systemctl 超时");
        } else if (detail.isEmpty()) {
            detail = tr("systemctl 退出码 %1").arg(exit_code);
        }
        finish(false, detail);
    }

    void on_error(QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !busy_) {
            return;
        }
        timer_.stop();
        finish(false, process_.errorString());
    }

    void on_timeout() {
        if (!busy_) {
            return;
        }
        timed_out_ = true;
        process_.kill();
        if (!process_.waitForFinished(500) && busy_) {
            finish(false, tr("systemctl 超时"));
        }
    }

    void finish(bool ok, QString error) {
        if (!busy_) {
            return;
        }
        timer_.stop();
        busy_ = false;
        auto callback = std::move(callback_);
        callback_ = {};
        if (callback) {
            callback(ok, error);
        }
        emit finished(action_, ok, error);
    }

    QProcess process_;
    QTimer timer_;
    Callback callback_;
    Action action_{Action::Start};
    bool busy_{false};
    bool timed_out_{false};
};

} // namespace teleop::app
