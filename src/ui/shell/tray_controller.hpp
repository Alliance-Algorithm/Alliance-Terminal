#pragma once

#include <memory>

#include <QAction>
#include <QCursor>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QMessageBox>
#include <QObject>
#include <QPushButton>
#include <QString>
#include <QSystemTrayIcon>

#include "core/log.hpp"
#include "ui/app_controller.hpp"
#include "ui/shell/node_supervisor.hpp"

namespace terminal::ui {

class TrayController final : public QObject {
    Q_OBJECT

public:
    TrayController(AppController& app, NodeSupervisor& supervisor, QObject* parent = nullptr)
        : QObject(parent)
        , app_{app}
        , supervisor_{supervisor}
        , menu_{std::make_unique<QMenu>()}
        , tray_{this} {
        QIcon icon{QStringLiteral(":/icons/alliance-terminal.png")};
        if (icon.isNull()) {
            icon = QIcon::fromTheme(QStringLiteral("alliance-terminal"));
        }
        tray_.setIcon(icon);
        tray_.setToolTip(tr("Alliance-Terminal"));
        build_menu();
        tray_.setContextMenu(menu_.get());

        connect(&app_, &AppController::snapshotChanged, this, &TrayController::refresh_state);
        connect(&supervisor_, &NodeSupervisor::stateChanged, this, &TrayController::refresh_state);
        connect(
            &app_, &AppController::closeWindowRequested, this,
            &TrayController::handle_main_window_close);

        available_ = QSystemTrayIcon::isSystemTrayAvailable();
        if (available_) {
            tray_.show();
        }

        // 若平台未提供 D-Bus SNI / dbusmenu 原生托盘菜单（platformMenu 为空）且在 xcb 下，
        // 说明退化为旧 X11 XEmbed 托盘；改用实时指针位置弹出 QMenu 作为兜底。
        const bool has_platform_menu = (menu_->platformMenu() != nullptr);
        const bool xembed_fallback =
            available_ && !has_platform_menu
            && QGuiApplication::platformName().compare(QStringLiteral("xcb"), Qt::CaseInsensitive)
                   == 0;
        if (xembed_fallback) {
            tray_.setContextMenu(nullptr);
        }

        connect(
            &tray_, &QSystemTrayIcon::activated, this,
            [this, xembed_fallback](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    app_.showMainWindow();
                } else if (xembed_fallback && reason == QSystemTrayIcon::Context) {
                    menu_->popup(QCursor::pos());
                }
            });

        const char* backend =
            !available_ ? "unavailable"
                        : (has_platform_menu ? "sni-dbus"
                                             : (xembed_fallback ? "xembed-fallback" : "platform"));
        core::log_info(
            core::kLogUi, "tray available={} backend={} platform={}", available_, backend,
            QGuiApplication::platformName().toStdString());
        app_.set_tray_available(available_);
        refresh_state();
    }

    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;
    TrayController(TrayController&&) = delete;
    TrayController& operator=(TrayController&&) = delete;

    ~TrayController() override { tray_.hide(); }

    [[nodiscard]] bool available() const noexcept { return available_; }

public slots:
    void handle_main_window_close() {
        if (available_) {
            app_.hideMainWindow();
            return;
        }
        // 容器或无托盘桌面环境下避免把窗口藏到后台找不回，直接走确认退出流程。
        quit_application();
    }

    void quit_application() {
        if (quitting_) {
            return;
        }
        if (!confirm_exit()) {
            return;
        }
        quitting_ = true;
        supervisor_.shutdown_for_quit([this](bool ok, const QString& error) {
            if (!ok) {
                quitting_ = false;
                QMessageBox::warning(
                    nullptr, tr("无法退出"), tr("停止通信进程失败：%1").arg(error));
                return;
            }
            emit quitRequested();
        });
    }

signals:
    void quitRequested();

private:
    void build_menu() {
        panel_action_ = menu_->addAction(tr("显示主窗口"));
        connect(panel_action_, &QAction::triggered, this, [this] { app_.showMainWindow(); });

        record_action_ = menu_->addAction(tr("开始内录"));
        connect(record_action_, &QAction::triggered, this, [this] { app_.toggleRecord(); });

        node_menu_ = menu_->addMenu(tr("通信进程"));
        node_mode_action_ = node_menu_->addAction(tr("归属：探测中"));
        node_mode_action_->setEnabled(false);
        node_status_action_ = node_menu_->addAction(tr("链路：未连接"));
        node_status_action_->setEnabled(false);
        node_menu_->addSeparator();

        restart_action_ = node_menu_->addAction(tr("重启通信进程"));
        connect(restart_action_, &QAction::triggered, this, &TrayController::restart_node);
        stop_action_ = node_menu_->addAction(tr("关闭通信进程…"));
        connect(stop_action_, &QAction::triggered, this, &TrayController::stop_node);
        connect(node_menu_, &QMenu::aboutToShow, this, &TrayController::refresh_state);

        menu_->addSeparator();
        settings_action_ = menu_->addAction(tr("设置"));
        connect(settings_action_, &QAction::triggered, this, [this] {
            app_.openSettings(QStringLiteral("layout"));
        });
        menu_->addSeparator();
        quit_action_ = menu_->addAction(tr("退出"));
        connect(quit_action_, &QAction::triggered, this, &TrayController::quit_application);
        connect(menu_.get(), &QMenu::aboutToShow, this, &TrayController::refresh_state);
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
        const bool match = app_.inMatch();
        const bool recording = app_.recordActive();
        QString text =
            match ? tr("目前正处于比赛中，确定关闭通信进程吗？关闭后机器人将收不到控制数据。")
                  : tr("关闭后机器人将收不到控制数据，只能靠机器人侧失效保护。");
        if (recording) {
            text += tr("\n关闭会结束当前录制并封盘。");
        }
        return confirm(
            match ? tr("高危确认：目前正处于比赛中") : tr("关闭通信进程"), text, tr("关闭"),
            match ? QMessageBox::Critical : QMessageBox::Warning);
    }

    bool confirm_exit() {
        const bool match = app_.inMatch();
        const bool recording = app_.recordActive();
        const bool managed = supervisor_.can_manage();

        if (!managed) {
            QString text = tr("确定退出前端界面吗？当前通信进程为外部实例，退出不会停止它。");
            return confirm(tr("退出 Alliance-Terminal"), text, tr("退出"), QMessageBox::Question);
        }

        const QString target_label =
            supervisor_.ownership() == NodeSupervisor::Ownership::ChildProcess ? tr("内嵌通信进程")
                                                                               : tr("通信进程服务");
        QString text =
            match ? tr("目前正处于比赛中，确定退出吗？退出会一并停止%1，机器人将收不到控制数据。")
                        .arg(target_label)
                  : tr("确定退出吗？退出会一并停止%1。").arg(target_label);
        if (recording) {
            text += tr("\n退出会结束当前录制并封盘。");
        }
        return confirm(
            match ? tr("高危确认：目前正处于比赛中") : tr("退出 Alliance-Terminal"), text,
            tr("退出"), match ? QMessageBox::Critical : QMessageBox::Warning);
    }

    void restart_node() {
        supervisor_.restart([this](bool ok, const QString& error) {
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
        supervisor_.stop([this](bool ok, const QString& error) {
            if (!ok) {
                QMessageBox::warning(
                    nullptr, tr("无法关闭通信进程"), tr("关闭通信进程失败：%1").arg(error));
            }
        });
    }

    void refresh_state() {
        const bool active = app_.link_active();
        const bool recording = app_.recordActive();
        const bool managed = supervisor_.can_manage();

        tray_.setToolTip(
            active
                ? tr("Alliance-Terminal - 通信进程已连接（%1）").arg(supervisor_.ownership_label())
                : tr("Alliance-Terminal - 通信进程未连接"));

        if (record_action_ != nullptr) {
            record_action_->setEnabled(active);
            record_action_->setText(recording ? tr("停止内录") : tr("开始内录"));
        }
        if (node_mode_action_ != nullptr) {
            node_mode_action_->setText(tr("归属：%1").arg(supervisor_.ownership_label()));
        }
        if (node_status_action_ != nullptr) {
            node_status_action_->setText(active ? tr("链路：已连接") : tr("链路：未连接"));
        }
        if (restart_action_ != nullptr) {
            restart_action_->setEnabled(managed && !supervisor_.busy());
        }
        if (stop_action_ != nullptr) {
            stop_action_->setEnabled(managed && !supervisor_.busy());
        }
    }

    AppController& app_;
    NodeSupervisor& supervisor_;
    std::unique_ptr<QMenu> menu_;
    QSystemTrayIcon tray_;
    QMenu* node_menu_{nullptr};
    QAction* panel_action_{nullptr};
    QAction* record_action_{nullptr};
    QAction* node_mode_action_{nullptr};
    QAction* node_status_action_{nullptr};
    QAction* restart_action_{nullptr};
    QAction* stop_action_{nullptr};
    QAction* settings_action_{nullptr};
    QAction* quit_action_{nullptr};
    bool available_{false};
    bool quitting_{false};
};

} // namespace terminal::ui
