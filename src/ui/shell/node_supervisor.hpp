#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "core/log.hpp"
#include "ui/client_paths.hpp"

namespace terminal::ui {

struct NodeSupervisorConfig {
    std::string ui_socket;
    std::string video_socket;
    std::string explicit_node_bin;
    std::string client_exe_dir;
    std::string config_file;
    bool autostart_enabled{true};
    bool forward_socket_args{false};
    int direct_probe_ms{250};
};

// 三级启动兜底与进程归属管理器：
// 1. 直连已有 ui.sock（后台探测 systemd 是否托管该实例，否则归类为外部实例不越权强杀）；
// 2. systemd --user 已安装 terminal-node.service 时通过 systemctl --user 拉起；
// 3. 无 systemd（容器 / AppImage 便携模式）直接拉起同包/构建树内的 terminal-node 子进程。
class NodeSupervisor final : public QObject {
    Q_OBJECT

public:
    enum class Ownership : std::uint8_t {
        Unknown,
        External,
        Systemd,
        ChildProcess,
    };

    enum class Phase : std::uint8_t {
        Idle,
        ProbingDirect,
        ProbingSystemd,
        StartingSystemd,
        StartingChild,
        Running,
        Stopped,
        Failed,
    };

    using Callback = std::function<void(bool ok, const QString& error)>;

    explicit NodeSupervisor(NodeSupervisorConfig config, QObject* parent = nullptr)
        : QObject(parent)
        , config_{std::move(config)} {
        systemctl_.setProcessChannelMode(QProcess::SeparateChannels);
        connect(
            &systemctl_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            &NodeSupervisor::on_systemctl_finished);
        connect(&systemctl_, &QProcess::errorOccurred, this, &NodeSupervisor::on_systemctl_error);

        systemctl_timer_.setSingleShot(true);
        connect(&systemctl_timer_, &QTimer::timeout, this, &NodeSupervisor::on_systemctl_timeout);

        direct_probe_timer_.setSingleShot(true);
        connect(
            &direct_probe_timer_, &QTimer::timeout, this, &NodeSupervisor::on_direct_probe_timeout);

        child_.setProcessChannelMode(QProcess::ForwardedChannels);
        connect(
            &child_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            &NodeSupervisor::on_child_finished);
        connect(&child_, &QProcess::errorOccurred, this, &NodeSupervisor::on_child_error);

        child_stop_timer_.setSingleShot(true);
        connect(&child_stop_timer_, &QTimer::timeout, this, &NodeSupervisor::on_child_stop_timeout);
    }

    ~NodeSupervisor() override {
        direct_probe_timer_.stop();
        systemctl_timer_.stop();
        child_stop_timer_.stop();
        if (systemctl_.state() != QProcess::NotRunning) {
            systemctl_.kill();
            (void)systemctl_.waitForFinished(500);
        }
        if (child_.state() != QProcess::NotRunning) {
            child_intentional_stop_ = true;
            child_.terminate();
            if (!child_.waitForFinished(3000)) {
                child_.kill();
                (void)child_.waitForFinished(1000);
            }
        }
    }

    NodeSupervisor(const NodeSupervisor&) = delete;
    NodeSupervisor& operator=(const NodeSupervisor&) = delete;
    NodeSupervisor(NodeSupervisor&&) = delete;
    NodeSupervisor& operator=(NodeSupervisor&&) = delete;

    [[nodiscard]] Ownership ownership() const noexcept { return ownership_; }
    [[nodiscard]] Phase phase() const noexcept { return phase_; }
    [[nodiscard]] bool busy() const noexcept { return systemctl_busy_ || child_stopping_; }
    [[nodiscard]] bool can_manage() const noexcept {
        return ownership_ == Ownership::Systemd || ownership_ == Ownership::ChildProcess;
    }
    [[nodiscard]] QString status_message() const { return status_message_; }
    [[nodiscard]] qint64 child_pid() const noexcept {
        return child_.state() == QProcess::Running ? child_.processId() : 0;
    }

    [[nodiscard]] QString ownership_name() const {
        switch (ownership_) {
        case Ownership::Unknown: return QStringLiteral("unknown");
        case Ownership::External: return QStringLiteral("external");
        case Ownership::Systemd: return QStringLiteral("systemd");
        case Ownership::ChildProcess: return QStringLiteral("child");
        }
        return QStringLiteral("unknown");
    }

    [[nodiscard]] QString ownership_label() const {
        switch (ownership_) {
        case Ownership::Unknown: return tr("探测中");
        case Ownership::External: return tr("外部实例");
        case Ownership::Systemd: return tr("systemd 服务");
        case Ownership::ChildProcess: return tr("内嵌子进程");
        }
        return tr("未知");
    }

    void start_supervision(bool already_active) {
        if (started_) {
            return;
        }
        started_ = true;
        if (already_active) {
            on_link_active();
            return;
        }
        if (!config_.autostart_enabled) {
            set_state(Ownership::External, Phase::Idle, {});
            return;
        }
        set_state(Ownership::Unknown, Phase::ProbingDirect, {});
        direct_probe_timer_.start(config_.direct_probe_ms > 0 ? config_.direct_probe_ms : 250);
    }

    void on_link_active() {
        if (phase_ == Phase::ProbingDirect) {
            direct_probe_timer_.stop();
            probe_existing_systemd();
            return;
        }
        if (phase_ == Phase::StartingSystemd || phase_ == Phase::StartingChild) {
            set_state(ownership_, Phase::Running, {});
        } else if (ownership_ == Ownership::Unknown) {
            probe_existing_systemd();
        }
    }

    void restart(Callback callback = {}) {
        if (busy()) {
            invoke(std::move(callback), false, tr("通信进程操作正在进行中"));
            return;
        }
        if (ownership_ == Ownership::Systemd) {
            run_systemctl(
                SysAction::Restart,
                {QStringLiteral("--user"), QStringLiteral("--no-pager"), QStringLiteral("restart"),
                 QStringLiteral("terminal-node.service")},
                16'000, std::move(callback));
            return;
        }
        if (ownership_ == Ownership::ChildProcess) {
            stop_child([this, cb = std::move(callback)](bool ok, const QString& err) mutable {
                if (!ok) {
                    invoke(std::move(cb), false, err);
                    return;
                }
                const bool launched = launch_child();
                invoke(
                    std::move(cb), launched,
                    launched
                        ? QString{}
                        : (status_message_.isEmpty() ? tr("重启子进程失败") : status_message_));
            });
            return;
        }
        invoke(std::move(callback), false, tr("当前为外部启动的通信进程，请自行重启"));
    }

    void stop(Callback callback = {}) {
        if (busy()) {
            invoke(std::move(callback), false, tr("通信进程操作正在进行中"));
            return;
        }
        if (ownership_ == Ownership::Systemd) {
            run_systemctl(
                SysAction::Stop,
                {QStringLiteral("--user"), QStringLiteral("--no-pager"), QStringLiteral("stop"),
                 QStringLiteral("terminal-node.service")},
                15'000, [this, cb = std::move(callback)](bool ok, const QString& err) mutable {
                    if (ok) {
                        set_state(Ownership::Systemd, Phase::Stopped, tr("通信进程已手动停止"));
                    }
                    invoke(std::move(cb), ok, err);
                });
            return;
        }
        if (ownership_ == Ownership::ChildProcess) {
            stop_child(std::move(callback));
            return;
        }
        invoke(std::move(callback), false, tr("当前为外部启动的通信进程，前端不越权停止"));
    }

    // 退出前端前的收尾：仅停止归属为 Systemd 或 ChildProcess 的实例，不碰外部实例。
    void shutdown_for_quit(Callback callback) {
        direct_probe_timer_.stop();
        if (ownership_ == Ownership::Systemd) {
            stop(std::move(callback));
            return;
        }
        if (ownership_ == Ownership::ChildProcess) {
            stop_child(std::move(callback));
            return;
        }
        invoke(std::move(callback), true, {});
    }

signals:
    void stateChanged();

private:
    enum class SysAction : std::uint8_t {
        ProbeActive,
        ProbeLoaded,
        Start,
        Stop,
        Restart,
    };

    static void invoke(Callback cb, bool ok, const QString& error) {
        if (cb) {
            cb(ok, error);
        }
    }

    void set_state(Ownership next_owner, Phase next_phase, QString message) {
        if (ownership_ == next_owner && phase_ == next_phase && status_message_ == message) {
            return;
        }
        ownership_ = next_owner;
        phase_ = next_phase;
        status_message_ = std::move(message);
        emit stateChanged();
    }

    void on_direct_probe_timeout() {
        if (phase_ != Phase::ProbingDirect) {
            return;
        }
        // Tier 2 探测：systemd --user 可达且已安装 terminal-node.service 才走 systemd。
        set_state(Ownership::Unknown, Phase::ProbingSystemd, {});
        run_systemctl(
            SysAction::ProbeLoaded,
            {QStringLiteral("--user"), QStringLiteral("show"), QStringLiteral("-p"),
             QStringLiteral("LoadState"), QStringLiteral("--value"),
             QStringLiteral("terminal-node.service")},
            2'500, {});
    }

    void probe_existing_systemd() {
        run_systemctl(
            SysAction::ProbeActive,
            {QStringLiteral("--user"), QStringLiteral("is-active"), QStringLiteral("--quiet"),
             QStringLiteral("terminal-node.service")},
            2'000, {});
    }

    void run_systemctl(SysAction action, QStringList args, int timeout_ms, Callback callback) {
        if (systemctl_busy_) {
            invoke(std::move(callback), false, tr("systemctl 正忙"));
            return;
        }
        systemctl_busy_ = true;
        systemctl_timed_out_ = false;
        sys_action_ = action;
        sys_callback_ = std::move(callback);
        systemctl_.setProgram(QStringLiteral("systemctl"));
        systemctl_.setArguments(args);
        systemctl_.start();
        systemctl_timer_.start(timeout_ms);
    }

    void on_systemctl_finished(int exit_code, QProcess::ExitStatus exit_status) {
        if (!systemctl_busy_) {
            return;
        }
        systemctl_timer_.stop();
        const bool ok =
            exit_status == QProcess::NormalExit && exit_code == 0 && !systemctl_timed_out_;
        const QString stdout_text =
            QString::fromLocal8Bit(systemctl_.readAllStandardOutput()).trimmed();
        QString err_text = QString::fromLocal8Bit(systemctl_.readAllStandardError()).trimmed();
        if (err_text.isEmpty()) {
            err_text = stdout_text;
        }
        if (systemctl_timed_out_) {
            err_text = tr("systemctl 超时");
        } else if (!ok && err_text.isEmpty()) {
            err_text = tr("systemctl 退出码 %1").arg(exit_code);
        }

        const SysAction finished_action = sys_action_;
        auto cb = std::move(sys_callback_);
        sys_callback_ = {};
        systemctl_busy_ = false;

        switch (finished_action) {
        case SysAction::ProbeActive:
            if (ok) {
                core::log_info(core::kLogUi, "node supervisor classified active node as systemd");
                set_state(Ownership::Systemd, Phase::Running, {});
            } else {
                core::log_info(core::kLogUi, "node supervisor classified active node as external");
                set_state(Ownership::External, Phase::Running, {});
            }
            invoke(std::move(cb), true, {});
            return;

        case SysAction::ProbeLoaded:
            if (ok && stdout_text == QStringLiteral("loaded")) {
                core::log_info(
                    core::kLogUi, "node supervisor Tier 2: starting terminal-node.service");
                set_state(
                    Ownership::Systemd, Phase::StartingSystemd,
                    tr("正在通过 systemd 启动通信进程…"));
                run_systemctl(
                    SysAction::Start,
                    {QStringLiteral("--user"), QStringLiteral("--no-pager"),
                     QStringLiteral("start"), QStringLiteral("terminal-node.service")},
                    8'000, {});
            } else {
                core::log_info(
                    core::kLogUi, "node supervisor Tier 3: systemd --user unavailable or unit "
                                  "missing, launching child");
                (void)launch_child();
            }
            return;

        case SysAction::Start:
            if (ok) {
                set_state(Ownership::Systemd, Phase::Running, {});
            } else {
                core::log_warn(
                    core::kLogUi,
                    "systemd start terminal-node.service failed ({}), falling back to Tier 3 child",
                    err_text.toStdString());
                if (!launch_child()) {
                    set_state(
                        Ownership::Systemd, Phase::Failed,
                        tr("无法启动 terminal-node：%1").arg(err_text));
                }
            }
            invoke(std::move(cb), ok, ok ? QString{} : err_text);
            return;

        case SysAction::Stop:
        case SysAction::Restart: invoke(std::move(cb), ok, ok ? QString{} : err_text); return;
        }
    }

    void on_systemctl_error(QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !systemctl_busy_) {
            return;
        }
        systemctl_timer_.stop();
        const SysAction finished_action = sys_action_;
        auto cb = std::move(sys_callback_);
        sys_callback_ = {};
        systemctl_busy_ = false;

        if (finished_action == SysAction::ProbeActive) {
            set_state(Ownership::External, Phase::Running, {});
            invoke(std::move(cb), true, {});
            return;
        }
        if (finished_action == SysAction::ProbeLoaded) {
            core::log_info(
                core::kLogUi, "systemctl binary unavailable, falling back to Tier 3 child process");
            (void)launch_child();
            return;
        }
        invoke(std::move(cb), false, systemctl_.errorString());
    }

    void on_systemctl_timeout() {
        if (!systemctl_busy_) {
            return;
        }
        systemctl_timed_out_ = true;
        systemctl_.kill();
    }

    bool launch_child() {
        const auto bin = find_node_binary(config_.explicit_node_bin, config_.client_exe_dir);
        if (!bin.has_value()) {
            core::log_error(core::kLogUi, "Tier 3 fallback failed: terminal-node binary not found");
            set_state(
                Ownership::Unknown, Phase::Failed,
                tr("未找到 terminal-node 可执行文件，请检查安装或传入 --node-bin"));
            return false;
        }

        QStringList args;
        if (config_.forward_socket_args) {
            if (!config_.ui_socket.empty()) {
                args << QStringLiteral("--ui-socket") << QString::fromStdString(config_.ui_socket);
            }
            if (!config_.video_socket.empty()) {
                args << QStringLiteral("--video-socket")
                     << QString::fromStdString(config_.video_socket);
            }
        }
        if (!config_.config_file.empty()) {
            args << QStringLiteral("--config") << QString::fromStdString(config_.config_file);
        }

        child_intentional_stop_ = false;
        child_.setProgram(QString::fromStdString(*bin));
        child_.setArguments(args);
        child_.start();
        if (!child_.waitForStarted(3'000)) {
            const QString err = child_.errorString();
            core::log_error(
                core::kLogUi, "Tier 3 child start failed path={} reason={}", *bin,
                err.toStdString());
            set_state(
                Ownership::ChildProcess, Phase::Failed,
                tr("无法拉起本地 terminal-node：%1").arg(err));
            return false;
        }

        core::log_info(
            core::kLogUi, "node supervisor Tier 3 started child pid={} path={}",
            static_cast<long long>(child_.processId()), *bin);
        set_state(Ownership::ChildProcess, Phase::StartingChild, {});
        return true;
    }

    void stop_child(Callback callback) {
        if (child_.state() == QProcess::NotRunning) {
            set_state(Ownership::ChildProcess, Phase::Stopped, {});
            invoke(std::move(callback), true, {});
            return;
        }
        child_intentional_stop_ = true;
        child_stopping_ = true;
        child_stop_callback_ = std::move(callback);
        child_.terminate();
        child_stop_timer_.start(5'000);
        emit stateChanged();
    }

    void on_child_finished(int exit_code, QProcess::ExitStatus exit_status) {
        child_stop_timer_.stop();
        const bool was_stopping = child_stopping_;
        child_stopping_ = false;
        auto cb = std::move(child_stop_callback_);
        child_stop_callback_ = {};

        if (was_stopping || child_intentional_stop_) {
            core::log_info(
                core::kLogUi, "Tier 3 child terminal-node stopped cleanly exit_code={}", exit_code);
            set_state(Ownership::ChildProcess, Phase::Stopped, {});
            invoke(std::move(cb), true, {});
            return;
        }

        const QString reason = exit_status == QProcess::CrashExit
                                 ? tr("内嵌 terminal-node 异常崩溃（退出码 %1）").arg(exit_code)
                                 : tr("内嵌 terminal-node 已退出（退出码 %1）").arg(exit_code);
        core::log_warn(core::kLogUi, "Tier 3 child exited unexpectedly code={}", exit_code);
        set_state(Ownership::ChildProcess, Phase::Failed, reason);
    }

    void on_child_error(QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && child_stopping_) {
            child_stop_timer_.stop();
            child_stopping_ = false;
            auto cb = std::move(child_stop_callback_);
            child_stop_callback_ = {};
            invoke(std::move(cb), false, child_.errorString());
        }
    }

    void on_child_stop_timeout() {
        if (!child_stopping_) {
            return;
        }
        core::log_warn(core::kLogUi, "Tier 3 child stop timed out, sending SIGKILL");
        child_.kill();
    }

    NodeSupervisorConfig config_;
    QProcess systemctl_;
    QTimer systemctl_timer_;
    QTimer direct_probe_timer_;
    SysAction sys_action_{SysAction::ProbeActive};
    Callback sys_callback_;
    bool systemctl_busy_{false};
    bool systemctl_timed_out_{false};

    QProcess child_;
    QTimer child_stop_timer_;
    Callback child_stop_callback_;
    bool child_stopping_{false};
    bool child_intentional_stop_{false};

    bool started_{false};
    Ownership ownership_{Ownership::Unknown};
    Phase phase_{Phase::Idle};
    QString status_message_;
};

} // namespace terminal::ui
