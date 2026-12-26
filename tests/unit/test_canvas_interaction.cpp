#include <cmath>
#include <gtest/gtest.h>
#include <string>

#include <QApplication>
#include <QCoreApplication>
#include <QEventLoop>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointF>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "ui/app_controller.hpp"
#include "ui/layout/layout_controller.hpp"
#include "ui/video/video_surface_controller.hpp"

namespace {

using namespace terminal::ui;
using namespace terminal::ui::layout;

void flush_events(int rounds = 5) {
    for (int i = 0; i < rounds; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
}

QQuickItem* find_visual_item(QQuickItem* root, const QString& name) {
    if (root == nullptr) {
        return nullptr;
    }
    if (root->objectName() == name) {
        return root;
    }
    for (auto* child : root->childItems()) {
        if (auto* found = find_visual_item(child, name); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

QQuickItem* find_quick_item(QQuickWindow* win, const QString& name) {
    return find_visual_item(win != nullptr ? win->contentItem() : nullptr, name);
}

QPointF item_center_in_window(const QQuickItem* item) {
    return item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
}

void send_mouse(
    QQuickWindow* win, QEvent::Type type, QPointF pos, Qt::MouseButton button,
    Qt::MouseButtons buttons) {
    QMouseEvent ev(type, pos, pos, button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(win, &ev);
    flush_events(2);
}

void click_item(QQuickWindow* win, const QQuickItem* item) {
    const QPointF p = item_center_in_window(item);
    send_mouse(win, QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton);
    send_mouse(win, QEvent::MouseButtonRelease, p, Qt::LeftButton, Qt::NoButton);
}

void drag_item_by(QQuickWindow* win, const QQuickItem* item, double dx, double dy) {
    const QPointF start = item_center_in_window(item);
    send_mouse(win, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    constexpr int kSteps = 8;
    for (int i = 1; i <= kSteps; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSteps);
        const QPointF cur(start.x() + dx * t, start.y() + dy * t);
        send_mouse(win, QEvent::MouseMove, cur, Qt::NoButton, Qt::LeftButton);
    }
    const QPointF end(start.x() + dx, start.y() + dy);
    send_mouse(win, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
}

const GridItem* find_grid(const LayoutController& ctrl, std::string_view id) {
    for (const auto& item : ctrl.current_grid_items()) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

const HudItem* find_hud(const LayoutController& ctrl, std::string_view id) {
    for (const auto& item : ctrl.current_hud_items()) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

TEST(CanvasInteraction, GridAndHudEditRemoveDragResizeAndFullscreenWorkEndToEnd) {
    UiClientConfig ui_cfg{};
    ui_cfg.socket_path = "/tmp/at_unused_interaction_ui.sock";
    AppController app_ctrl(
        std::move(ui_cfg), "/tmp/at_unused_interaction_video.sock", "/tmp/at_mods",
        QStringLiteral("1.0.0"));
    video::VideoSurfaceController video_ctrl("/tmp/at_unused_interaction_video.sock", false);
    LayoutController layout_ctrl(std::string{}, std::string{});

    QObject::connect(
        &layout_ctrl, &LayoutController::preferencesChanged, &app_ctrl,
        [&layout_ctrl, &app_ctrl]() { app_ctrl.apply_window_mode(layout_ctrl.windowMode()); });

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("app"), &app_ctrl);
    engine.rootContext()->setContextProperty(QStringLiteral("videoController"), &video_ctrl);
    engine.rootContext()->setContextProperty(QStringLiteral("layoutController"), &layout_ctrl);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    ASSERT_FALSE(engine.rootObjects().isEmpty());

    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    ASSERT_NE(window, nullptr);
    app_ctrl.attach_main_window(window);
    window->resize(1100, 660);
    window->show();
    {
        QEventLoop wait_map;
        QTimer::singleShot(150, &wait_map, &QEventLoop::quit);
        wait_map.exec();
    }

    // -------------------------------------------------------------------------
    // 1. Grid 编辑模式：小卡片点 X 移除、resize 挤压邻卡、drag 互换位置
    // -------------------------------------------------------------------------
    layout_ctrl.enterEditMode();
    flush_events(6);
    ASSERT_EQ(layout_ctrl.current_grid_items().size(), 7U);

    // 1a. 点击小卡片 health-summary 的 X 按钮必须真正移除它。
    auto* rm_health = find_quick_item(window, QStringLiteral("removeBtn_health-summary"));
    ASSERT_NE(rm_health, nullptr);
    ASSERT_TRUE(rm_health->isVisible());
    click_item(window, rm_health);
    flush_events(6);
    EXPECT_EQ(layout_ctrl.current_grid_items().size(), 6U);
    EXPECT_EQ(find_grid(layout_ctrl, "health-summary"), nullptr);

    // 加回 health-summary（自动落回 18,0 6x2）。
    ASSERT_TRUE(layout_ctrl.addCard(QStringLiteral("health-summary")));
    flush_events(6);
    ASSERT_EQ(layout_ctrl.current_grid_items().size(), 7U);

    // 1b. 拖动 video-feed 右下角缩放手柄向右 ~160px（约 +3 列）：放大 video-feed 并挤压
    // tactical-map。
    auto* resize_video = find_quick_item(window, QStringLiteral("resizeHandle_video-feed"));
    ASSERT_NE(resize_video, nullptr);
    ASSERT_TRUE(resize_video->isVisible());
    drag_item_by(window, resize_video, 160.0, 0.0);
    flush_events(6);
    const auto* video_after = find_grid(layout_ctrl, "video-feed");
    const auto* map_after = find_grid(layout_ctrl, "tactical-map");
    ASSERT_NE(video_after, nullptr);
    ASSERT_NE(map_after, nullptr);
    EXPECT_GT(video_after->rect.col_span, 12);
    EXPECT_LT(map_after->rect.col_span, 12);
    EXPECT_EQ(video_after->rect.col + video_after->rect.col_span, map_after->rect.col);

    // 1c. 在 push / swap 模式下拖动小卡片 health-summary 向左跨过 match-top：两者顺利互换。
    layout_ctrl.restoreDefaultActiveCanvas();
    flush_events(6);
    auto* move_health = find_quick_item(window, QStringLiteral("moveArea_health-summary"));
    ASSERT_NE(move_health, nullptr);
    drag_item_by(window, move_health, -420.0, 0.0);
    flush_events(6);
    const auto* health_swapped = find_grid(layout_ctrl, "health-summary");
    const auto* match_swapped = find_grid(layout_ctrl, "match-top");
    ASSERT_NE(health_swapped, nullptr);
    ASSERT_NE(match_swapped, nullptr);
    EXPECT_EQ(health_swapped->rect.col, 0);
    EXPECT_EQ(match_swapped->rect.col, 6);

    // -------------------------------------------------------------------------
    // 2. HUD 编辑模式：拖动、缩放、点 X 移除（且顶栏不遮挡顶部 match-top 卡片）
    // -------------------------------------------------------------------------
    layout_ctrl.setCanvasMode(QStringLiteral("hud"));
    flush_events(10);
    ASSERT_EQ(layout_ctrl.current_hud_items().size(), 3U);

    // 2a. 拖动 ally-robots 向右 +140px、向下 +60px。
    const HudItem ally_before = *find_hud(layout_ctrl, "ally-robots");
    auto* move_ally = find_quick_item(window, QStringLiteral("moveArea_ally-robots"));
    ASSERT_NE(move_ally, nullptr);
    ASSERT_TRUE(move_ally->isVisible());
    drag_item_by(window, move_ally, 140.0, 60.0);
    flush_events(6);
    const auto* ally_moved = find_hud(layout_ctrl, "ally-robots");
    ASSERT_NE(ally_moved, nullptr);
    EXPECT_GT(ally_moved->x, ally_before.x + 0.05);
    EXPECT_GT(ally_moved->y, ally_before.y + 0.04);

    // 2b. 拖动 ally-robots 右下角缩放手柄向右 +100px、向下 +60px。
    const HudItem ally_pre_resize = *ally_moved;
    auto* resize_ally = find_quick_item(window, QStringLiteral("resizeHandle_ally-robots"));
    ASSERT_NE(resize_ally, nullptr);
    drag_item_by(window, resize_ally, 100.0, 60.0);
    flush_events(6);
    const auto* ally_resized = find_hud(layout_ctrl, "ally-robots");
    ASSERT_NE(ally_resized, nullptr);
    EXPECT_GT(ally_resized->w, ally_pre_resize.w + 0.04);
    EXPECT_GT(ally_resized->h, ally_pre_resize.h + 0.04);

    // 2c. 点击顶部小卡片 match-top 的 X 按钮（不被 EditBar 遮挡）成功移除。
    auto* rm_match = find_quick_item(window, QStringLiteral("removeBtn_match-top"));
    ASSERT_NE(rm_match, nullptr);
    ASSERT_TRUE(rm_match->isVisible());
    click_item(window, rm_match);
    flush_events(6);
    EXPECT_EQ(layout_ctrl.current_hud_items().size(), 2U);
    EXPECT_EQ(find_hud(layout_ctrl, "match-top"), nullptr);

    // -------------------------------------------------------------------------
    // 3. F11 全屏切换往返（走真实 QKeyEvent 快捷键）：windowed -> FullScreen -> windowed 恢复原尺寸
    // -------------------------------------------------------------------------
    layout_ctrl.cancelEditMode();
    flush_events(6);
    const QSize original_size = window->size();

    QKeyEvent f11_press(QEvent::KeyPress, Qt::Key_F11, Qt::NoModifier);
    QKeyEvent f11_release(QEvent::KeyRelease, Qt::Key_F11, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &f11_press);
    QCoreApplication::sendEvent(window, &f11_release);
    {
        QEventLoop wait_fs;
        QTimer::singleShot(300, &wait_fs, &QEventLoop::quit);
        wait_fs.exec();
    }
    EXPECT_EQ(layout_ctrl.windowMode(), QStringLiteral("borderless_fullscreen"));
    EXPECT_EQ(window->visibility(), QWindow::FullScreen);

    QKeyEvent f11_press2(QEvent::KeyPress, Qt::Key_F11, Qt::NoModifier);
    QKeyEvent f11_release2(QEvent::KeyRelease, Qt::Key_F11, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &f11_press2);
    QCoreApplication::sendEvent(window, &f11_release2);
    {
        QEventLoop wait_norm;
        QTimer::singleShot(300, &wait_norm, &QEventLoop::quit);
        wait_norm.exec();
    }
    EXPECT_EQ(layout_ctrl.windowMode(), QStringLiteral("windowed"));
    EXPECT_NE(window->visibility(), QWindow::FullScreen);
    EXPECT_EQ(window->size(), original_size)
        << "actual size=" << window->width() << "x" << window->height()
        << " expected=" << original_size.width() << "x" << original_size.height();
}

} // namespace

int main(int argc, char** argv) {
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
