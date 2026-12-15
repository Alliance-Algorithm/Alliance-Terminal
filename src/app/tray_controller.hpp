#pragma once

#include <memory>

#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QMessageBox>
#include <QObject>
#include <QPushButton>
#include <QString>
#include <QSystemTrayIcon>

#include "app/service_controller.hpp"
#include "core/log.hpp"
#include "ui/app_bridge.hpp"

namespace teleop::app {

class TrayController final : public QObject {
    Q_OBJECT

public:
    TrayController(ui::AppBridge& bridge, ServiceController& service, QObject* parent = nullptr)
        : QObject(parent)
        , bridge_{bridge}
        , service_{service}
        , menu_{std::make_unique<QMenu>()}
        , tray_{this} {
        QIcon icon{QStringLiteral(":/teleop-client.png")};
        if (icon.isNull()) {
            icon = QIcon::fromTheme(QStringLiteral("teleop-client"));
        }
        tray_.setIcon(icon);
        tray_.setToolTip(tr("Alliance Terminal"));
        build_menu();
        tray_.setContextMenu(menu_.get());
        connect(
            &tray_, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    bridge_.showMainWindow();
                }
            });
        connect(&bridge_, &ui::AppBridge::snapshotChanged, this, &TrayController::refresh_state);
        available_ = QSystemTrayIcon::isSystemTrayAvailable();
        core::log_info(core::kLogUi, "tray available={}", available_);
        if (available_) {
            tray_.show();
        }
        bridge_.set_tray_available(available_);
        refresh_state();
    }

    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;
    TrayController(TrayController&&) = delete;
    TrayController& operator=(TrayController&&) = delete;

    ~TrayController() override { tray_.hide(); }

    [[nodiscard]] bool available() const noexcept { return available_; }

signals:
    void quitRequested();

private:
    void build_menu() {
        panel_action_ = menu_->addAction(tr("面板"));
        connect(panel_action_, &QAction::triggered, this, [this] { bridge_.showMainWindow(); });

        status_action_ = menu_->addAction(tr("状态"));
        connect(status_action_, &QAction::triggered, this, [this] { bridge_.showHealthWindow(); });

        node_menu_ = menu_->addMenu(tr("通信进程"));
        node_status_action_ = node_menu_->addAction(tr("显示状态"));
        connect(
            node_status_action_, &QAction::triggered, this, [this] { bridge_.showHealthWindow(); });
        restart_action_ = node_menu_->addAction(tr("重启通信进程"));
        connect(restart_action_, &QAction::triggered, this, &TrayController::restart_node);
        stop_action_ = node_menu_->addAction(tr("关闭通信进程…"));
        connect(stop_action_, &QAction::triggered, this, &TrayController::stop_node);
        connect(node_menu_, &QMenu::aboutToShow, this, &TrayController::refresh_state);

        menu_->addSeparator();
        settings_action_ = menu_->addAction(tr("设置"));
        connect(
            settings_action_, &QAction::triggered, this, [this] { bridge_.showSettingsWindow(); });
        menu_->addSeparator();
        quit_action_ = menu_->addAction(tr("退出"));
        connect(quit_action_, &QAction::triggered, this, &TrayController::quit_application);
    }

    bool confirm(
        const QString& title, const QString& text, const QString& accept_label,
        QMessageBox::Icon icon) {
        QMessageBox box{icon, title, text, QMessageBox::NoButton};
        auto* cancel = box.addButton(tr("取消"), QMessageBox::RejectRole);
        auto* accept = box.addButton(accept_label, QMessageBox::DestructiveRole);
        box.setDefaultButton(cancel);
        box.exec();
        return box.clickedButton() == accept;
    }

    bool confirm_stop_node() {
        const bool match = bridge_.inMatch();
        const bool recording = bridge_.recordActive();
        QString text =
            match ? tr("目前正处于比赛中，确定关闭通信进程吗？关闭后机器人将收不到控制数据。")
                  : tr("关闭后机器人将收不到控制数据，只能靠机器人侧失效保护。");
        if (recording) {
            text += tr("\n关闭会结束当前录制。");
        }
        return confirm(
            match ? tr("目前正处于比赛中") : tr("关闭通信进程"), text, tr("关闭"),
            match ? QMessageBox::Critical : QMessageBox::Warning);
    }

    bool confirm_exit() {
        const bool match = bridge_.inMatch();
        const bool recording = bridge_.recordActive();
        QString text = match ? tr("目前正处于比赛中，确定退出吗？退出会一并停止通信进程。")
                             : tr("退出会一并停止通信进程。");
        if (recording) {
            text += tr("\n退出会结束本次录制。");
        }
        return confirm(
            match ? tr("目前正处于比赛中") : tr("退出"), text, tr("退出"),
            match ? QMessageBox::Critical : QMessageBox::Warning);
    }

    void restart_node() {
        service_.restart([this](bool ok, const QString& error) {
            if (!ok) {
                QMessageBox::warning(
                    nullptr, tr("无法重启通信进程"), tr("重启通信进程失败：%1").arg(error));
            }
        });
    }

    void stop_node() {
        if (!confirm_stop_node()) {
            return;
        }
        service_.stop([this](bool ok, const QString& error) {
            if (!ok) {
                QMessageBox::warning(
                    nullptr, tr("无法关闭通信进程"), tr("关闭通信进程失败：%1").arg(error));
            }
        });
    }

    void quit_application() {
        if (!confirm_exit()) {
            return;
        }
        service_.stop([this](bool ok, const QString& error) {
            if (!ok) {
                QMessageBox::warning(
                    nullptr, tr("无法退出"), tr("停止通信进程失败：%1").arg(error));
                return;
            }
            emit quitRequested();
        });
    }

    void refresh_state() {
        const bool active = bridge_.linkState() == QStringLiteral("active");
        tray_.setToolTip(
            active ? tr("Alliance Terminal - 通信进程已连接")
                   : tr("Alliance Terminal - 通信进程未连接"));
        if (node_status_action_ != nullptr) {
            node_status_action_->setText(
                active ? tr("显示状态（已连接）") : tr("显示状态（未连接）"));
        }
    }

    ui::AppBridge& bridge_;
    ServiceController& service_;
    std::unique_ptr<QMenu> menu_;
    QSystemTrayIcon tray_;
    QMenu* node_menu_{nullptr};
    QAction* panel_action_{nullptr};
    QAction* status_action_{nullptr};
    QAction* node_status_action_{nullptr};
    QAction* restart_action_{nullptr};
    QAction* stop_action_{nullptr};
    QAction* settings_action_{nullptr};
    QAction* quit_action_{nullptr};
    bool available_{false};
};

} // namespace teleop::app
