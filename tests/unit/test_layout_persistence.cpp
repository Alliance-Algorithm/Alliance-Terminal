#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "ui/layout/layout_controller.hpp"

namespace {

using namespace terminal::ui::layout;

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const char* prefix)
        : path{
              std::filesystem::temp_directory_path()
              / (std::string{prefix} + "_" + std::to_string(::getpid()))} {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

TEST(LayoutPersistence, TransactionalEditSaveCancelAndActiveCanvasReset) {
    TempDir dir{"at_layout_persist"};
    const std::string client_json = (dir.path / "client.json").string();
    const std::string layout_json = (dir.path / "layout.json").string();

    {
        LayoutController ctrl(client_json, layout_json);
        EXPECT_EQ(ctrl.canvasMode(), QStringLiteral("grid"));
        EXPECT_EQ(ctrl.active_grid_items().size(), 7U);
        EXPECT_EQ(ctrl.active_hud_items().size(), 3U);

        // 编辑态移除卡片再点放弃修改：必须完整回滚，不写盘。
        ctrl.enterEditMode();
        EXPECT_TRUE(ctrl.editing());
        ctrl.removeCard(QStringLiteral("health-summary"));
        EXPECT_EQ(ctrl.current_grid_items().size(), 6U);
        EXPECT_TRUE(ctrl.dirty());
        ctrl.cancelEditMode();
        EXPECT_FALSE(ctrl.editing());
        EXPECT_EQ(ctrl.active_grid_items().size(), 7U);
        EXPECT_FALSE(std::filesystem::exists(layout_json));

        // 编辑态改动并保存锁定：原子落盘。
        ctrl.enterEditMode();
        ctrl.removeCard(QStringLiteral("enemy-robots"));
        ASSERT_TRUE(ctrl.saveEditMode());
        EXPECT_FALSE(ctrl.editing());
        EXPECT_EQ(ctrl.active_grid_items().size(), 6U);
        EXPECT_TRUE(std::filesystem::exists(layout_json));

        // 切到 HUD 画板，添加一个卡片并调整透明度，保存。
        ctrl.setCanvasMode(QStringLiteral("hud"));
        ctrl.setVideoRotationDeg(180);
        ctrl.enterEditMode();
        ASSERT_TRUE(ctrl.addCard(QStringLiteral("health-summary")));
        ctrl.setHudCardOpacity(QStringLiteral("health-summary"), 0.55);
        ASSERT_TRUE(ctrl.saveEditMode());
        EXPECT_EQ(ctrl.active_hud_items().size(), 4U);
    }

    // 重新实例化验证持久化往返。
    {
        LayoutController reloaded(client_json, layout_json);
        EXPECT_EQ(reloaded.canvasMode(), QStringLiteral("hud"));
        EXPECT_EQ(reloaded.videoRotationDeg(), 180);
        EXPECT_EQ(reloaded.active_grid_items().size(), 6U);
        EXPECT_EQ(reloaded.active_hud_items().size(), 4U);

        // 在 HUD 画板恢复默认：只重置 HUD（4 -> 3），不能影响 grid 已定制的 6 张卡。
        reloaded.restoreDefaultActiveCanvas();
        EXPECT_EQ(reloaded.active_hud_items().size(), 3U);
        EXPECT_EQ(reloaded.active_grid_items().size(), 6U);
    }
}

TEST(LayoutPersistence, CorruptJsonFallsBackAndUnknownModIdsPreserved) {
    TempDir dir{"at_layout_corrupt"};
    const std::string client_json = (dir.path / "client.json").string();
    const std::string layout_json = (dir.path / "layout.json").string();

    // 写入损坏 JSON：不能崩溃，自动回退默认布局。
    {
        std::ofstream out{layout_json};
        out << "{ not valid json !!!";
    }
    {
        LayoutController ctrl(client_json, layout_json);
        EXPECT_EQ(ctrl.active_grid_items().size(), 7U);
        EXPECT_EQ(ctrl.active_hud_items().size(), 3U);
    }

    // 写入含未知 M4 Mod ID 的合法布局：读盘忽略未知展示但写盘透传保留。
    {
        std::ofstream out{layout_json};
        out << R"({
          "schema_version": 1,
          "grid": {
            "cols": 24,
            "rows": 14,
            "items": [
              {"id": "video-feed", "col": 0, "row": 0, "colSpan": 12, "rowSpan": 7},
              {"id": "mod-supercap", "col": 12, "row": 0, "colSpan": 6, "rowSpan": 4}
            ]
          },
          "hud": {
            "items": [
              {"id": "match-top", "x": 0.25, "y": 0.02, "w": 0.50, "h": 0.10, "opacity": 0.8},
              {"id": "mod-supercap", "x": 0.70, "y": 0.70, "w": 0.20, "h": 0.18, "opacity": 0.75}
            ]
          }
        })";
    }
    {
        LayoutController ctrl(client_json, layout_json);
        EXPECT_EQ(ctrl.active_grid_items().size(), 1U);
        EXPECT_EQ(ctrl.active_hud_items().size(), 1U);
        ctrl.enterEditMode();
        ASSERT_TRUE(ctrl.saveEditMode());
    }

    QFile f(QString::fromStdString(layout_json));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    const auto doc = QJsonDocument::fromJson(f.readAll());
    ASSERT_TRUE(doc.isObject());
    const auto grid_items = doc.object()
                                .value(QStringLiteral("grid"))
                                .toObject()
                                .value(QStringLiteral("items"))
                                .toArray();
    bool saw_mod = false;
    for (const auto& entry : grid_items) {
        if (entry.toObject().value(QStringLiteral("id")).toString()
            == QStringLiteral("mod-supercap")) {
            saw_mod = true;
        }
    }
    EXPECT_TRUE(saw_mod);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
