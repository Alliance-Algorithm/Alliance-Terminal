#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include "core/config.hpp"
#include "core/log.hpp"
#include "ui/layout/card_catalog.hpp"
#include "ui/layout/grid_layout_engine.hpp"
#include "ui/layout/hud_layout_engine.hpp"

namespace terminal::ui::layout {

inline constexpr int kClientConfigSchemaVersion = 1;
inline constexpr int kLayoutSchemaVersion = 1;

// 稳定行标识的 Grid 模型：拖拽/挤开/缩放期间仅发 dataChanged，不销毁任何 QML CardHost /
// VideoOutput。
class GridLayoutModel final : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles : int {
        CardIdRole = Qt::UserRole + 1,
        TitleRole,
        DescriptionRole,
        SourceRole,
        QmlUrlRole,
        ImplementedInM3Role,
        MinColsRole,
        MinRowsRole,
        ColRole,
        RowRole,
        ColSpanRole,
        RowSpanRole,
        DisplacedRole,
    };

    struct Entry {
        std::string id;
        QString card_id;
        QString title;
        QString description;
        QString source;
        QString qml_url;
        bool implemented_in_m3{false};
        int min_cols{4};
        int min_rows{2};
        int col{0};
        int row{0};
        int col_span{1};
        int row_span{1};
        bool displaced{false};

        bool same_data(const Entry& other) const noexcept {
            return col == other.col && row == other.row && col_span == other.col_span
                && row_span == other.row_span && displaced == other.displaced
                && title == other.title && qml_url == other.qml_url;
        }
    };

    explicit GridLayoutModel(QObject* parent = nullptr)
        : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex& parent = QModelIndex()) const override {
        return parent.isValid() ? 0 : static_cast<int>(entries_.size());
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
        if (!index.isValid() || index.row() < 0
            || static_cast<std::size_t>(index.row()) >= entries_.size()) {
            return {};
        }
        const auto& e = entries_[static_cast<std::size_t>(index.row())];
        switch (role) {
        case CardIdRole: return e.card_id;
        case TitleRole: return e.title;
        case DescriptionRole: return e.description;
        case SourceRole: return e.source;
        case QmlUrlRole: return e.qml_url;
        case ImplementedInM3Role: return e.implemented_in_m3;
        case MinColsRole: return e.min_cols;
        case MinRowsRole: return e.min_rows;
        case ColRole: return e.col;
        case RowRole: return e.row;
        case ColSpanRole: return e.col_span;
        case RowSpanRole: return e.row_span;
        case DisplacedRole: return e.displaced;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        return {
            {CardIdRole, QByteArrayLiteral("cardId")},
            {TitleRole, QByteArrayLiteral("title")},
            {DescriptionRole, QByteArrayLiteral("description")},
            {SourceRole, QByteArrayLiteral("source")},
            {QmlUrlRole, QByteArrayLiteral("qmlUrl")},
            {ImplementedInM3Role, QByteArrayLiteral("implementedInM3")},
            {MinColsRole, QByteArrayLiteral("minCols")},
            {MinRowsRole, QByteArrayLiteral("minRows")},
            {ColRole, QByteArrayLiteral("col")},
            {RowRole, QByteArrayLiteral("row")},
            {ColSpanRole, QByteArrayLiteral("colSpan")},
            {RowSpanRole, QByteArrayLiteral("rowSpan")},
            {DisplacedRole, QByteArrayLiteral("displaced")},
        };
    }

    void sync(const std::vector<Entry>& target) {
        std::unordered_set<std::string> target_ids;
        target_ids.reserve(target.size());
        for (const auto& t : target) {
            target_ids.insert(t.id);
        }

        // 先删除不再存在的卡片行。
        for (int i = static_cast<int>(entries_.size()) - 1; i >= 0; --i) {
            if (!target_ids.contains(entries_[static_cast<std::size_t>(i)].id)) {
                beginRemoveRows(QModelIndex(), i, i);
                entries_.erase(entries_.begin() + i);
                endRemoveRows();
            }
        }

        // 再原地更新已存在行，追加新增行。
        for (const auto& t : target) {
            int found = -1;
            for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
                if (entries_[static_cast<std::size_t>(i)].id == t.id) {
                    found = i;
                    break;
                }
            }
            if (found >= 0) {
                auto& existing = entries_[static_cast<std::size_t>(found)];
                if (!existing.same_data(t)) {
                    existing = t;
                    const QModelIndex idx = index(found, 0);
                    emit dataChanged(idx, idx);
                }
            } else {
                const int row = static_cast<int>(entries_.size());
                beginInsertRows(QModelIndex(), row, row);
                entries_.push_back(t);
                endInsertRows();
            }
        }
    }

private:
    std::vector<Entry> entries_;
};

// 稳定行标识的 HUD 模型：移动/缩放/调透明度仅发 dataChanged，保持 CardHost 实例存活。
class HudLayoutModel final : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles : int {
        CardIdRole = Qt::UserRole + 1,
        TitleRole,
        DescriptionRole,
        SourceRole,
        QmlUrlRole,
        ImplementedInM3Role,
        MinNormWRole,
        MinNormHRole,
        NormXRole,
        NormYRole,
        NormWRole,
        NormHRole,
        CardOpacityRole,
        SelectedRole,
    };

    struct Entry {
        std::string id;
        QString card_id;
        QString title;
        QString description;
        QString source;
        QString qml_url;
        bool implemented_in_m3{false};
        double min_norm_w{0.10};
        double min_norm_h{0.08};
        double x{0.0};
        double y{0.0};
        double w{0.2};
        double h{0.2};
        double opacity{0.85};
        bool selected{false};

        bool same_data(const Entry& other) const noexcept {
            return std::abs(x - other.x) < 1e-6 && std::abs(y - other.y) < 1e-6
                && std::abs(w - other.w) < 1e-6 && std::abs(h - other.h) < 1e-6
                && std::abs(opacity - other.opacity) < 1e-5 && selected == other.selected
                && title == other.title && qml_url == other.qml_url;
        }
    };

    explicit HudLayoutModel(QObject* parent = nullptr)
        : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex& parent = QModelIndex()) const override {
        return parent.isValid() ? 0 : static_cast<int>(entries_.size());
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
        if (!index.isValid() || index.row() < 0
            || static_cast<std::size_t>(index.row()) >= entries_.size()) {
            return {};
        }
        const auto& e = entries_[static_cast<std::size_t>(index.row())];
        switch (role) {
        case CardIdRole: return e.card_id;
        case TitleRole: return e.title;
        case DescriptionRole: return e.description;
        case SourceRole: return e.source;
        case QmlUrlRole: return e.qml_url;
        case ImplementedInM3Role: return e.implemented_in_m3;
        case MinNormWRole: return e.min_norm_w;
        case MinNormHRole: return e.min_norm_h;
        case NormXRole: return e.x;
        case NormYRole: return e.y;
        case NormWRole: return e.w;
        case NormHRole: return e.h;
        case CardOpacityRole: return e.opacity;
        case SelectedRole: return e.selected;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        return {
            {CardIdRole, QByteArrayLiteral("cardId")},
            {TitleRole, QByteArrayLiteral("title")},
            {DescriptionRole, QByteArrayLiteral("description")},
            {SourceRole, QByteArrayLiteral("source")},
            {QmlUrlRole, QByteArrayLiteral("qmlUrl")},
            {ImplementedInM3Role, QByteArrayLiteral("implementedInM3")},
            {MinNormWRole, QByteArrayLiteral("minNormW")},
            {MinNormHRole, QByteArrayLiteral("minNormH")},
            {NormXRole, QByteArrayLiteral("normX")},
            {NormYRole, QByteArrayLiteral("normY")},
            {NormWRole, QByteArrayLiteral("normW")},
            {NormHRole, QByteArrayLiteral("normH")},
            {CardOpacityRole, QByteArrayLiteral("cardOpacity")},
            {SelectedRole, QByteArrayLiteral("selected")},
        };
    }

    void sync(const std::vector<Entry>& target) {
        std::unordered_set<std::string> target_ids;
        target_ids.reserve(target.size());
        for (const auto& t : target) {
            target_ids.insert(t.id);
        }

        for (int i = static_cast<int>(entries_.size()) - 1; i >= 0; --i) {
            if (!target_ids.contains(entries_[static_cast<std::size_t>(i)].id)) {
                beginRemoveRows(QModelIndex(), i, i);
                entries_.erase(entries_.begin() + i);
                endRemoveRows();
            }
        }

        for (const auto& t : target) {
            int found = -1;
            for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
                if (entries_[static_cast<std::size_t>(i)].id == t.id) {
                    found = i;
                    break;
                }
            }
            if (found >= 0) {
                auto& existing = entries_[static_cast<std::size_t>(found)];
                if (!existing.same_data(t)) {
                    existing = t;
                    const QModelIndex idx = index(found, 0);
                    emit dataChanged(idx, idx);
                }
            } else {
                const int row = static_cast<int>(entries_.size());
                beginInsertRows(QModelIndex(), row, row);
                entries_.push_back(t);
                endInsertRows();
            }
        }
    }

private:
    std::vector<Entry> entries_;
};

// 双画板自定义布局与偏好持久化控制器：
// - 持有 CardCatalog、grid (24x14) 与 hud (16:9 归一化) 两套独立布局；
// - 编辑模式采用草稿事务（保存并锁定原子写入 layout.json / 放弃修改回滚）；
// - 未知卡片 ID（如 M4 暂时禁用的第三方 Mod）在读盘与写盘间透传保留，避免丢失槽位。
class LayoutController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString canvasMode READ canvasMode WRITE setCanvasMode NOTIFY preferencesChanged)
    Q_PROPERTY(QString windowMode READ windowMode WRITE setWindowMode NOTIFY preferencesChanged)
    Q_PROPERTY(
        QString collisionMode READ collisionMode WRITE setCollisionMode NOTIFY preferencesChanged)
    Q_PROPERTY(int videoRotationDeg READ videoRotationDeg WRITE setVideoRotationDeg NOTIFY
                   preferencesChanged)
    Q_PROPERTY(bool editing READ editing NOTIFY editingChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY editingChanged)
    Q_PROPERTY(int gridCols READ gridCols CONSTANT)
    Q_PROPERTY(int gridRows READ gridRows CONSTANT)
    Q_PROPERTY(QObject* gridModel READ gridModel CONSTANT)
    Q_PROPERTY(QObject* hudModel READ hudModel CONSTANT)
    Q_PROPERTY(QVariantList availableCards READ availableCards NOTIFY layoutChanged)
    Q_PROPERTY(QString selectedHudCardId READ selectedHudCardId NOTIFY hudSelectionChanged)
    Q_PROPERTY(QString selectedHudCardTitle READ selectedHudCardTitle NOTIFY hudSelectionChanged)
    Q_PROPERTY(double selectedHudOpacity READ selectedHudOpacity NOTIFY hudSelectionChanged)
    Q_PROPERTY(QString selectedHudSummary READ selectedHudSummary NOTIFY hudSelectionChanged)
    Q_PROPERTY(QVariantList activeSnapGuides READ activeSnapGuides NOTIFY hudDragChanged)
    Q_PROPERTY(QString gridDraggingId READ gridDraggingId NOTIFY gridDragChanged)
    Q_PROPERTY(bool gridGhostValid READ gridGhostValid NOTIFY gridDragChanged)
    Q_PROPERTY(QVariantMap gridGhostRect READ gridGhostRect NOTIFY gridDragChanged)

public:
    LayoutController(
        std::string client_config_path, std::string layout_path, QObject* parent = nullptr)
        : QObject(parent)
        , client_config_path_{std::move(client_config_path)}
        , layout_path_{std::move(layout_path)}
        , active_grid_{catalog_.default_grid_layout()}
        , active_hud_{catalog_.default_hud_layout()}
        , grid_model_{this}
        , hud_model_{this} {
        load_client_config();
        load_layout_file();
        sync_models();
    }

    LayoutController(const LayoutController&) = delete;
    LayoutController& operator=(const LayoutController&) = delete;
    LayoutController(LayoutController&&) = delete;
    LayoutController& operator=(LayoutController&&) = delete;

    [[nodiscard]] const CardCatalog& catalog() const noexcept { return catalog_; }
    [[nodiscard]] const std::vector<GridItem>& active_grid_items() const noexcept {
        return active_grid_;
    }
    [[nodiscard]] const std::vector<HudItem>& active_hud_items() const noexcept {
        return active_hud_;
    }
    [[nodiscard]] const std::vector<GridItem>& current_grid_items() const noexcept {
        return editing_ ? draft_grid_ : active_grid_;
    }
    [[nodiscard]] const std::vector<HudItem>& current_hud_items() const noexcept {
        return editing_ ? draft_hud_ : active_hud_;
    }

    [[nodiscard]] QObject* gridModel() noexcept { return &grid_model_; }
    [[nodiscard]] QObject* hudModel() noexcept { return &hud_model_; }

    [[nodiscard]] QString canvasMode() const {
        const auto name = canvas_mode_name(canvas_mode_);
        return QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
    }
    void setCanvasMode(const QString& mode) {
        const auto parsed = parse_canvas_mode(mode.toStdString());
        if (!parsed.has_value() || *parsed == canvas_mode_) {
            return;
        }
        cancel_active_drags();
        canvas_mode_ = *parsed;
        if (editing_) {
            ensure_hud_selection();
        }
        save_client_config();
        sync_models();
        emit preferencesChanged();
        emit layoutChanged();
        emit hudSelectionChanged();
    }

    [[nodiscard]] QString windowMode() const { return window_mode_; }
    void setWindowMode(const QString& mode) {
        if (mode != QStringLiteral("windowed") && mode != QStringLiteral("borderless_fullscreen")) {
            return;
        }
        if (window_mode_ == mode) {
            return;
        }
        window_mode_ = mode;
        save_client_config();
        emit preferencesChanged();
    }

    Q_INVOKABLE void toggleFullscreen() {
        setWindowMode(
            window_mode_ == QStringLiteral("borderless_fullscreen")
                ? QStringLiteral("windowed")
                : QStringLiteral("borderless_fullscreen"));
    }

    [[nodiscard]] QString collisionMode() const {
        const auto name = collision_mode_name(collision_mode_);
        return QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
    }
    void setCollisionMode(const QString& mode) {
        const auto parsed = parse_collision_mode(mode.toStdString());
        if (!parsed.has_value() || *parsed == collision_mode_) {
            return;
        }
        collision_mode_ = *parsed;
        save_client_config();
        emit preferencesChanged();
    }

    [[nodiscard]] int videoRotationDeg() const noexcept { return video_rotation_deg_; }
    void setVideoRotationDeg(int deg) {
        const int normalized = (deg == 180) ? 180 : 0;
        if (video_rotation_deg_ == normalized) {
            return;
        }
        video_rotation_deg_ = normalized;
        save_client_config();
        emit preferencesChanged();
    }

    Q_INVOKABLE void toggleVideoRotation() {
        setVideoRotationDeg(video_rotation_deg_ == 0 ? 180 : 0);
    }

    [[nodiscard]] bool editing() const noexcept { return editing_; }
    [[nodiscard]] bool dirty() const noexcept { return dirty_; }
    [[nodiscard]] int gridCols() const noexcept { return kGridCols; }
    [[nodiscard]] int gridRows() const noexcept { return kGridRows; }
    [[nodiscard]] QVariantList availableCards() const { return available_cards_qml_; }

    [[nodiscard]] QString selectedHudCardId() const { return selected_hud_id_; }
    [[nodiscard]] QString selectedHudCardTitle() const {
        const auto* spec = catalog_.find(selected_hud_id_.toStdString());
        return spec != nullptr
                 ? QString::fromUtf8(spec->title.data(), static_cast<qsizetype>(spec->title.size()))
                 : QString{};
    }
    [[nodiscard]] double selectedHudOpacity() const {
        const auto* item = find_hud_item_const(current_hud_items(), selected_hud_id_.toStdString());
        return item != nullptr ? item->opacity : 0.85;
    }
    [[nodiscard]] QString selectedHudSummary() const {
        const auto* item = find_hud_item_const(current_hud_items(), selected_hud_id_.toStdString());
        if (item == nullptr) {
            return QString{};
        }
        return QStringLiteral("%1%, %2% · %3%×%4%")
            .arg(std::lround(item->x * 100.0))
            .arg(std::lround(item->y * 100.0))
            .arg(std::lround(item->w * 100.0))
            .arg(std::lround(item->h * 100.0));
    }

    [[nodiscard]] QVariantList activeSnapGuides() const { return snap_guides_qml_; }
    [[nodiscard]] QString gridDraggingId() const { return grid_dragging_id_; }
    [[nodiscard]] bool gridGhostValid() const noexcept { return grid_ghost_valid_; }
    [[nodiscard]] QVariantMap gridGhostRect() const { return grid_ghost_rect_qml_; }

    // -------------------------------------------------------------------------
    // 编辑模式事务控制
    // -------------------------------------------------------------------------
    Q_INVOKABLE void enterEditMode() {
        if (editing_) {
            return;
        }
        draft_grid_ = active_grid_;
        draft_hud_ = active_hud_;
        editing_ = true;
        dirty_ = false;
        ensure_hud_selection();
        sync_models();
        emit editingChanged();
        emit layoutChanged();
        emit hudSelectionChanged();
    }

    Q_INVOKABLE bool saveEditMode() {
        if (!editing_) {
            return true;
        }
        cancel_active_drags();
        active_grid_ = draft_grid_;
        active_hud_ = draft_hud_;
        editing_ = false;
        dirty_ = false;
        const bool saved = save_layout_file();
        sync_models();
        emit editingChanged();
        emit layoutChanged();
        emit hudSelectionChanged();
        if (saved) {
            emit toastRequested(tr("布局已保存并锁定"), QStringLiteral("success"));
        } else {
            emit toastRequested(
                tr("布局写入磁盘失败，请检查配置目录权限"), QStringLiteral("error"));
        }
        return saved;
    }

    Q_INVOKABLE void cancelEditMode() {
        if (!editing_) {
            return;
        }
        cancel_active_drags();
        draft_grid_.clear();
        draft_hud_.clear();
        editing_ = false;
        dirty_ = false;
        sync_models();
        emit editingChanged();
        emit layoutChanged();
        emit hudSelectionChanged();
        emit toastRequested(tr("已放弃布局修改"), QStringLiteral("info"));
    }

    Q_INVOKABLE void restoreDefaultActiveCanvas() {
        cancel_active_drags();
        if (editing_) {
            if (canvas_mode_ == CanvasMode::Grid) {
                draft_grid_ = catalog_.default_grid_layout();
            } else {
                draft_hud_ = catalog_.default_hud_layout();
                ensure_hud_selection();
            }
            dirty_ = true;
            sync_models();
            emit editingChanged();
            emit layoutChanged();
            emit hudSelectionChanged();
            emit toastRequested(
                canvas_mode_ == CanvasMode::Grid ? tr("已重置网格画板，保存后生效")
                                                 : tr("已重置图传叠加画板，保存后生效"),
                QStringLiteral("info"));
            return;
        }

        if (canvas_mode_ == CanvasMode::Grid) {
            active_grid_ = catalog_.default_grid_layout();
        } else {
            active_hud_ = catalog_.default_hud_layout();
        }
        const bool saved = save_layout_file();
        sync_models();
        emit layoutChanged();
        emit hudSelectionChanged();
        emit toastRequested(
            saved ? (canvas_mode_ == CanvasMode::Grid ? tr("已恢复网格画板默认布局")
                                                      : tr("已恢复 HUD 画板默认布局"))
                  : tr("恢复默认失败：无法写入布局文件"),
            saved ? QStringLiteral("success") : QStringLiteral("error"));
    }

    // -------------------------------------------------------------------------
    // 卡片增删（仅在编辑模式生效）
    // -------------------------------------------------------------------------
    Q_INVOKABLE bool addCard(const QString& card_id) {
        if (!editing_) {
            return false;
        }
        const std::string id = card_id.toStdString();
        const auto* spec = catalog_.find(id);
        if (spec == nullptr || !spec->supports(canvas_mode_)) {
            return false;
        }
        const QString title =
            QString::fromUtf8(spec->title.data(), static_cast<qsizetype>(spec->title.size()));

        if (canvas_mode_ == CanvasMode::Grid) {
            if (detail::find_grid_item(draft_grid_, id) != nullptr) {
                return false;
            }
            const auto spot = find_free_grid_spot(
                draft_grid_, spec->default_cols, spec->default_rows, spec->min_cols,
                spec->min_rows);
            if (!spot.has_value()) {
                emit toastRequested(
                    tr("当前网格画板空间不足，请先缩小或移除其他卡片"), QStringLiteral("error"));
                return false;
            }
            draft_grid_.push_back(GridItem{id, *spot});
            dirty_ = true;
            sync_models();
            emit editingChanged();
            emit layoutChanged();
            emit toastRequested(tr("已添加「%1」").arg(title), QStringLiteral("success"));
            return true;
        }

        if (find_hud_item_const(draft_hud_, id) != nullptr) {
            return false;
        }
        const double offset = static_cast<double>(draft_hud_.size() % 5U) * 0.025;
        const HudItem added = clamp_hud_item(
            HudItem{
                .id = id,
                .x = 0.5 - spec->default_norm_w * 0.5 + offset,
                .y = 0.5 - spec->default_norm_h * 0.5 + offset,
                .w = spec->default_norm_w,
                .h = spec->default_norm_h,
                .opacity = spec->default_opacity,
            },
            spec->min_norm_w, spec->min_norm_h);
        draft_hud_.push_back(added);
        selected_hud_id_ = card_id;
        dirty_ = true;
        sync_models();
        emit editingChanged();
        emit layoutChanged();
        emit hudSelectionChanged();
        emit toastRequested(tr("已添加「%1」到 HUD 画板").arg(title), QStringLiteral("success"));
        return true;
    }

    Q_INVOKABLE void removeCard(const QString& card_id) {
        if (!editing_) {
            return;
        }
        cancel_active_drags();
        const std::string id = card_id.toStdString();
        const auto* spec = catalog_.find(id);
        const QString title =
            spec != nullptr
                ? QString::fromUtf8(spec->title.data(), static_cast<qsizetype>(spec->title.size()))
                : card_id;

        if (canvas_mode_ == CanvasMode::Grid) {
            const auto before = draft_grid_.size();
            draft_grid_.erase(
                std::remove_if(
                    draft_grid_.begin(), draft_grid_.end(),
                    [&](const GridItem& it) { return it.id == id; }),
                draft_grid_.end());
            if (draft_grid_.size() == before) {
                return;
            }
        } else {
            const auto before = draft_hud_.size();
            draft_hud_.erase(
                std::remove_if(
                    draft_hud_.begin(), draft_hud_.end(),
                    [&](const HudItem& it) { return it.id == id; }),
                draft_hud_.end());
            if (draft_hud_.size() == before) {
                return;
            }
            if (selected_hud_id_ == card_id) {
                selected_hud_id_.clear();
                ensure_hud_selection();
            }
        }
        dirty_ = true;
        sync_models();
        emit editingChanged();
        emit layoutChanged();
        emit hudSelectionChanged();
        emit toastRequested(tr("已移除「%1」").arg(title), QStringLiteral("info"));
    }

    // -------------------------------------------------------------------------
    // Grid 画板实时拖拽/缩放交互
    // -------------------------------------------------------------------------
    Q_INVOKABLE void beginGridDrag(const QString& card_id, const QString& kind_str) {
        if (!editing_ || canvas_mode_ != CanvasMode::Grid) {
            return;
        }
        const std::string id = card_id.toStdString();
        const auto* item = detail::find_grid_item(draft_grid_, id);
        if (item == nullptr) {
            return;
        }
        grid_drag_active_ = true;
        grid_dragging_id_ = card_id;
        grid_drag_kind_ =
            (kind_str == QStringLiteral("resize")) ? DragKind::Resize : DragKind::Move;
        grid_drag_orig_rect_ = item->rect;
        grid_drag_orig_layout_ = draft_grid_;
        grid_drag_last_cand_.reset();
        grid_drag_last_ptr_.reset();
        grid_drag_result_ = GridSolveResult::success(draft_grid_, item->rect);
        grid_ghost_valid_ = true;
        grid_ghost_rect_qml_ = grid_rect_to_map(item->rect);
        grid_displaced_set_.clear();
        sync_models();
        emit gridDragChanged();
    }

    Q_INVOKABLE void updateGridDrag(
        double dx_px, double dy_px, double pointer_x_px, double pointer_y_px, double stage_w_px,
        double stage_h_px) {
        if (!grid_drag_active_) {
            return;
        }
        const auto metrics = compute_grid_metrics(stage_w_px, stage_h_px);
        if (metrics.step_x_px <= 1.0 || metrics.step_y_px <= 1.0) {
            return;
        }

        const int d_col = static_cast<int>(std::lround(dx_px / metrics.step_x_px));
        const int d_row = static_cast<int>(std::lround(dy_px / metrics.step_y_px));
        GridRect cand{};
        if (grid_drag_kind_ == DragKind::Move) {
            cand = clamp_grid_rect(
                grid_drag_orig_rect_.col + d_col, grid_drag_orig_rect_.row + d_row,
                grid_drag_orig_rect_.col_span, grid_drag_orig_rect_.row_span);
        } else {
            const auto min_sz = card_min_grid_size(catalog_, grid_dragging_id_.toStdString());
            const int span_w = std::clamp(
                grid_drag_orig_rect_.col_span + d_col, min_sz.cols,
                kGridCols - grid_drag_orig_rect_.col);
            const int span_h = std::clamp(
                grid_drag_orig_rect_.row_span + d_row, min_sz.rows,
                kGridRows - grid_drag_orig_rect_.row);
            cand = GridRect{grid_drag_orig_rect_.col, grid_drag_orig_rect_.row, span_w, span_h};
        }

        const GridPoint ptr_grid{
            static_cast<int>(std::floor((pointer_x_px - kGridPadPx) / metrics.step_x_px)),
            static_cast<int>(std::floor((pointer_y_px - kGridPadPx) / metrics.step_y_px)),
        };

        if (grid_drag_last_cand_.has_value() && *grid_drag_last_cand_ == cand
            && grid_drag_last_ptr_.has_value() && grid_drag_last_ptr_->col == ptr_grid.col
            && grid_drag_last_ptr_->row == ptr_grid.row) {
            return;
        }
        grid_drag_last_cand_ = cand;
        grid_drag_last_ptr_ = ptr_grid;

        grid_drag_result_ = solve_grid_collision(
            collision_mode_, grid_drag_orig_layout_, grid_dragging_id_.toStdString(),
            grid_drag_orig_rect_, cand, grid_drag_kind_, ptr_grid, catalog_);

        grid_ghost_valid_ = grid_drag_result_.ok;
        grid_ghost_rect_qml_ =
            grid_rect_to_map(grid_drag_result_.ok ? grid_drag_result_.active_rect : cand);

        grid_displaced_set_.clear();
        if (grid_drag_result_.ok) {
            for (const auto& did : grid_drag_result_.displaced_ids) {
                grid_displaced_set_.insert(did);
            }
            draft_grid_ = grid_drag_result_.layout;
        } else {
            draft_grid_ = grid_drag_orig_layout_;
        }

        sync_models();
        emit gridDragChanged();
    }

    Q_INVOKABLE void finishGridDrag() {
        if (!grid_drag_active_) {
            return;
        }
        grid_drag_active_ = false;
        grid_dragging_id_.clear();
        grid_displaced_set_.clear();
        grid_drag_last_cand_.reset();
        grid_drag_last_ptr_.reset();

        if (grid_drag_result_.ok) {
            draft_grid_ = grid_drag_result_.layout;
            if (draft_grid_ != grid_drag_orig_layout_) {
                dirty_ = true;
                emit editingChanged();
            }
            if (!grid_drag_result_.summary.empty()) {
                emit toastRequested(
                    QString::fromUtf8(
                        grid_drag_result_.summary.data(),
                        static_cast<qsizetype>(grid_drag_result_.summary.size())),
                    QStringLiteral("success"));
            }
        } else {
            draft_grid_ = grid_drag_orig_layout_;
            if (!grid_drag_result_.reason.empty()) {
                emit toastRequested(
                    QString::fromUtf8(
                        grid_drag_result_.reason.data(),
                        static_cast<qsizetype>(grid_drag_result_.reason.size())),
                    QStringLiteral("error"));
            }
        }

        sync_models();
        emit gridDragChanged();
        emit layoutChanged();
    }

    // -------------------------------------------------------------------------
    // HUD 画板交互（选中、磁吸移动/缩放、单卡透明度）
    // -------------------------------------------------------------------------
    Q_INVOKABLE void selectHudCard(const QString& card_id) {
        if (selected_hud_id_ == card_id) {
            return;
        }
        selected_hud_id_ = card_id;
        sync_models();
        emit hudSelectionChanged();
    }

    Q_INVOKABLE void beginHudDrag(const QString& card_id, const QString& kind_str) {
        if (!editing_ || canvas_mode_ != CanvasMode::Hud) {
            return;
        }
        const auto* item = find_hud_item_const(draft_hud_, card_id.toStdString());
        if (item == nullptr) {
            return;
        }
        selected_hud_id_ = card_id;
        hud_drag_active_ = true;
        hud_drag_kind_ = (kind_str == QStringLiteral("resize")) ? DragKind::Resize : DragKind::Move;
        hud_drag_orig_item_ = *item;
        snap_guides_qml_.clear();
        sync_models();
        emit hudSelectionChanged();
        emit hudDragChanged();
    }

    Q_INVOKABLE void
        updateHudDrag(double dx_px, double dy_px, double viewport_w_px, double viewport_h_px) {
        if (!hud_drag_active_ || viewport_w_px <= 1.0 || viewport_h_px <= 1.0) {
            return;
        }
        auto* item = find_hud_item_mut(draft_hud_, hud_drag_orig_item_.id);
        if (item == nullptr) {
            return;
        }
        const auto* spec = catalog_.find(hud_drag_orig_item_.id);
        const double min_w = spec != nullptr ? spec->min_norm_w : 0.10;
        const double min_h = spec != nullptr ? spec->min_norm_h : 0.08;
        const double dx_norm = dx_px / viewport_w_px;
        const double dy_norm = dy_px / viewport_h_px;

        HudSolveResult solved{};
        if (hud_drag_kind_ == DragKind::Move) {
            solved = solve_hud_move(
                draft_hud_, hud_drag_orig_item_.id, hud_drag_orig_item_.x + dx_norm,
                hud_drag_orig_item_.y + dy_norm, hud_drag_orig_item_.w, hud_drag_orig_item_.h,
                item->opacity, min_w, min_h, true);
        } else {
            solved = solve_hud_resize(
                draft_hud_, hud_drag_orig_item_.id, hud_drag_orig_item_.x, hud_drag_orig_item_.y,
                hud_drag_orig_item_.w + dx_norm, hud_drag_orig_item_.h + dy_norm, item->opacity,
                min_w, min_h, true);
        }

        *item = solved.item;
        dirty_ = true;

        QVariantList guides;
        guides.reserve(static_cast<qsizetype>(solved.guides.size()));
        for (const auto& g : solved.guides) {
            QVariantMap gm;
            gm.insert(
                QStringLiteral("orientation"), g.orientation == SnapOrientation::Vertical
                                                   ? QStringLiteral("vertical")
                                                   : QStringLiteral("horizontal"));
            gm.insert(QStringLiteral("pos"), g.pos_norm);
            gm.insert(
                QStringLiteral("kind"),
                g.kind == SnapKind::Center
                    ? QStringLiteral("center")
                    : (g.kind == SnapKind::Sibling ? QStringLiteral("sibling")
                                                   : QStringLiteral("margin")));
            guides.append(gm);
        }
        snap_guides_qml_ = std::move(guides);

        sync_models();
        emit editingChanged();
        emit hudSelectionChanged();
        emit hudDragChanged();
    }

    Q_INVOKABLE void finishHudDrag() {
        if (!hud_drag_active_) {
            return;
        }
        hud_drag_active_ = false;
        snap_guides_qml_.clear();
        emit hudDragChanged();
        emit layoutChanged();
    }

    Q_INVOKABLE void setHudCardOpacity(const QString& card_id, double opacity) {
        if (!editing_ || canvas_mode_ != CanvasMode::Hud) {
            return;
        }
        auto* item = find_hud_item_mut(draft_hud_, card_id.toStdString());
        if (item == nullptr) {
            return;
        }
        const double clamped = clamp_hud_opacity(opacity);
        if (std::abs(item->opacity - clamped) < 1e-4) {
            return;
        }
        item->opacity = clamped;
        dirty_ = true;
        sync_models();
        emit editingChanged();
        emit hudSelectionChanged();
    }

    // -------------------------------------------------------------------------
    // QML 几何计算辅助（C++ 与 QML 像素计算单一真源）
    // -------------------------------------------------------------------------
    Q_INVOKABLE QVariantMap computeGridMetrics(double stage_w_px, double stage_h_px) const {
        const auto m = compute_grid_metrics(stage_w_px, stage_h_px);
        QVariantMap out;
        out.insert(QStringLiteral("cellW"), m.cell_w_px);
        out.insert(QStringLiteral("cellH"), m.cell_h_px);
        out.insert(QStringLiteral("stepX"), m.step_x_px);
        out.insert(QStringLiteral("stepY"), m.step_y_px);
        out.insert(QStringLiteral("gap"), kGridGapPx);
        out.insert(QStringLiteral("pad"), kGridPadPx);
        return out;
    }

    Q_INVOKABLE QVariantMap computeViewport16x9(double stage_w_px, double stage_h_px) const {
        const auto vp = compute_viewport_16x9(stage_w_px, stage_h_px);
        QVariantMap out;
        out.insert(QStringLiteral("x"), vp.x_px);
        out.insert(QStringLiteral("y"), vp.y_px);
        out.insert(QStringLiteral("w"), vp.w_px);
        out.insert(QStringLiteral("h"), vp.h_px);
        return out;
    }

signals:
    void preferencesChanged();
    void editingChanged();
    void layoutChanged();
    void hudSelectionChanged();
    void hudDragChanged();
    void gridDragChanged();
    void toastRequested(const QString& message, const QString& tone);

private:
    static const HudItem*
        find_hud_item_const(const std::vector<HudItem>& list, std::string_view id) noexcept {
        for (const auto& item : list) {
            if (item.id == id) {
                return &item;
            }
        }
        return nullptr;
    }

    static HudItem* find_hud_item_mut(std::vector<HudItem>& list, std::string_view id) noexcept {
        for (auto& item : list) {
            if (item.id == id) {
                return &item;
            }
        }
        return nullptr;
    }

    static QVariantMap grid_rect_to_map(const GridRect& rect) {
        QVariantMap map;
        map.insert(QStringLiteral("col"), rect.col);
        map.insert(QStringLiteral("row"), rect.row);
        map.insert(QStringLiteral("colSpan"), rect.col_span);
        map.insert(QStringLiteral("rowSpan"), rect.row_span);
        return map;
    }

    void cancel_active_drags() {
        if (grid_drag_active_) {
            grid_drag_active_ = false;
            grid_dragging_id_.clear();
            grid_displaced_set_.clear();
            grid_drag_last_cand_.reset();
            grid_drag_last_ptr_.reset();
            draft_grid_ = grid_drag_orig_layout_;
            emit gridDragChanged();
        }
        if (hud_drag_active_) {
            hud_drag_active_ = false;
            snap_guides_qml_.clear();
            emit hudDragChanged();
        }
    }

    void ensure_hud_selection() {
        const auto& list = current_hud_items();
        if (list.empty()) {
            selected_hud_id_.clear();
            return;
        }
        if (find_hud_item_const(list, selected_hud_id_.toStdString()) == nullptr) {
            selected_hud_id_ = QString::fromStdString(list.front().id);
        }
    }

    void load_client_config() {
        QFile file(QString::fromStdString(client_config_path_));
        if (!file.exists()) {
            return;
        }
        if (!file.open(QIODevice::ReadOnly)) {
            core::log_warn(
                core::kLogConfig, "failed to open client.json path={}", client_config_path_);
            return;
        }
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            core::log_warn(
                core::kLogConfig, "corrupt client.json ({}), using defaults",
                err.errorString().toStdString());
            return;
        }
        const auto obj = doc.object();
        if (const auto cm = parse_canvas_mode(
                obj.value(QStringLiteral("canvas_mode")).toString().toStdString());
            cm.has_value()) {
            canvas_mode_ = *cm;
        }
        const QString wm = obj.value(QStringLiteral("window_mode")).toString();
        if (wm == QStringLiteral("windowed") || wm == QStringLiteral("borderless_fullscreen")) {
            window_mode_ = wm;
        }
        if (const auto col = parse_collision_mode(
                obj.value(QStringLiteral("collision_mode")).toString().toStdString());
            col.has_value()) {
            collision_mode_ = *col;
        }
        const int rot = obj.value(QStringLiteral("video_rotation_deg")).toInt(0);
        video_rotation_deg_ = (rot == 180) ? 180 : 0;
    }

    void save_client_config() {
        if (client_config_path_.empty()) {
            return;
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("schema_version"), kClientConfigSchemaVersion);
        obj.insert(QStringLiteral("canvas_mode"), canvasMode());
        obj.insert(QStringLiteral("window_mode"), window_mode_);
        obj.insert(QStringLiteral("collision_mode"), collisionMode());
        obj.insert(QStringLiteral("video_rotation_deg"), video_rotation_deg_);

        const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
        const auto res = core::write_text_file_atomic(
            client_config_path_,
            std::string_view{bytes.constData(), static_cast<std::size_t>(bytes.size())});
        if (!res) {
            core::log_warn(
                core::kLogConfig, "failed to save client.json path={}", client_config_path_);
        }
    }

    void load_layout_file() {
        QFile file(QString::fromStdString(layout_path_));
        if (!file.exists()) {
            return;
        }
        if (!file.open(QIODevice::ReadOnly)) {
            core::log_warn(core::kLogConfig, "failed to open layout.json path={}", layout_path_);
            return;
        }
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            core::log_warn(
                core::kLogConfig, "corrupt layout.json ({}), falling back to defaults",
                err.errorString().toStdString());
            return;
        }
        const auto root = doc.object();
        if (root.value(QStringLiteral("schema_version")).toInt(0) != kLayoutSchemaVersion) {
            core::log_warn(
                core::kLogConfig, "unsupported layout.json schema_version, using defaults");
            return;
        }

        if (root.value(QStringLiteral("grid")).isObject()) {
            const auto grid_obj = root.value(QStringLiteral("grid")).toObject();
            const int file_cols = grid_obj.value(QStringLiteral("cols")).toInt(kGridCols);
            const int file_rows = grid_obj.value(QStringLiteral("rows")).toInt(kGridRows);
            if (file_cols == kGridCols && file_rows == kGridRows
                && grid_obj.value(QStringLiteral("items")).isArray()) {
                std::vector<GridItem> parsed_grid;
                QJsonArray preserved_unknown;
                std::unordered_set<std::string> seen;

                for (const auto& entry : grid_obj.value(QStringLiteral("items")).toArray()) {
                    if (!entry.isObject()) {
                        continue;
                    }
                    const auto io = entry.toObject();
                    const std::string id = io.value(QStringLiteral("id")).toString().toStdString();
                    if (id.empty() || !seen.insert(id).second) {
                        continue;
                    }
                    const auto* spec = catalog_.find(id);
                    if (spec == nullptr) {
                        preserved_unknown.append(io);
                        continue;
                    }
                    if (!spec->supports(CanvasMode::Grid)) {
                        continue;
                    }
                    GridRect rect{
                        io.value(QStringLiteral("col")).toInt(-1),
                        io.value(QStringLiteral("row")).toInt(-1),
                        io.value(QStringLiteral("colSpan")).toInt(0),
                        io.value(QStringLiteral("rowSpan")).toInt(0),
                    };
                    parsed_grid.push_back(GridItem{id, rect});
                }

                if (grid_layout_is_clean(parsed_grid, catalog_)) {
                    active_grid_ = std::move(parsed_grid);
                    unknown_grid_items_ = std::move(preserved_unknown);
                } else {
                    core::log_warn(
                        core::kLogConfig,
                        "layout.json grid items failed integrity check, restoring default grid");
                }
            }
        }

        if (root.value(QStringLiteral("hud")).isObject()) {
            const auto hud_obj = root.value(QStringLiteral("hud")).toObject();
            if (hud_obj.value(QStringLiteral("items")).isArray()) {
                std::vector<HudItem> parsed_hud;
                QJsonArray preserved_unknown;
                std::unordered_set<std::string> seen;

                for (const auto& entry : hud_obj.value(QStringLiteral("items")).toArray()) {
                    if (!entry.isObject()) {
                        continue;
                    }
                    const auto io = entry.toObject();
                    const std::string id = io.value(QStringLiteral("id")).toString().toStdString();
                    if (id.empty() || !seen.insert(id).second) {
                        continue;
                    }
                    const auto* spec = catalog_.find(id);
                    if (spec == nullptr) {
                        preserved_unknown.append(io);
                        continue;
                    }
                    if (!spec->supports(CanvasMode::Hud)) {
                        continue;
                    }
                    HudItem item{
                        .id = id,
                        .x = io.value(QStringLiteral("x")).toDouble(kHudMarginNorm),
                        .y = io.value(QStringLiteral("y")).toDouble(kHudMarginNorm),
                        .w = io.value(QStringLiteral("w")).toDouble(spec->default_norm_w),
                        .h = io.value(QStringLiteral("h")).toDouble(spec->default_norm_h),
                        .opacity =
                            io.value(QStringLiteral("opacity")).toDouble(spec->default_opacity),
                    };
                    parsed_hud.push_back(
                        clamp_hud_item(std::move(item), spec->min_norm_w, spec->min_norm_h));
                }

                active_hud_ = std::move(parsed_hud);
                unknown_hud_items_ = std::move(preserved_unknown);
            }
        }
    }

    bool save_layout_file() {
        if (layout_path_.empty()) {
            return true;
        }
        QJsonArray grid_arr;
        for (const auto& item : active_grid_) {
            QJsonObject io;
            io.insert(QStringLiteral("id"), QString::fromStdString(item.id));
            io.insert(QStringLiteral("col"), item.rect.col);
            io.insert(QStringLiteral("row"), item.rect.row);
            io.insert(QStringLiteral("colSpan"), item.rect.col_span);
            io.insert(QStringLiteral("rowSpan"), item.rect.row_span);
            grid_arr.append(io);
        }
        for (const auto& unknown : unknown_grid_items_) {
            grid_arr.append(unknown);
        }

        QJsonObject grid_obj;
        grid_obj.insert(QStringLiteral("cols"), kGridCols);
        grid_obj.insert(QStringLiteral("rows"), kGridRows);
        grid_obj.insert(QStringLiteral("items"), grid_arr);

        QJsonArray hud_arr;
        for (const auto& item : active_hud_) {
            QJsonObject io;
            io.insert(QStringLiteral("id"), QString::fromStdString(item.id));
            io.insert(QStringLiteral("x"), item.x);
            io.insert(QStringLiteral("y"), item.y);
            io.insert(QStringLiteral("w"), item.w);
            io.insert(QStringLiteral("h"), item.h);
            io.insert(QStringLiteral("opacity"), item.opacity);
            hud_arr.append(io);
        }
        for (const auto& unknown : unknown_hud_items_) {
            hud_arr.append(unknown);
        }

        QJsonObject hud_obj;
        hud_obj.insert(QStringLiteral("items"), hud_arr);

        QJsonObject root;
        root.insert(QStringLiteral("schema_version"), kLayoutSchemaVersion);
        root.insert(QStringLiteral("grid"), grid_obj);
        root.insert(QStringLiteral("hud"), hud_obj);

        const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
        const auto res = core::write_text_file_atomic(
            layout_path_,
            std::string_view{bytes.constData(), static_cast<std::size_t>(bytes.size())});
        if (!res) {
            core::log_error(core::kLogConfig, "failed to save layout.json path={}", layout_path_);
            return false;
        }
        return true;
    }

    QVariantMap card_spec_to_map(const CardSpec& spec) const {
        QVariantMap map;
        map.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        map.insert(
            QStringLiteral("title"),
            QString::fromUtf8(spec.title.data(), static_cast<qsizetype>(spec.title.size())));
        map.insert(
            QStringLiteral("description"),
            QString::fromUtf8(
                spec.description.data(), static_cast<qsizetype>(spec.description.size())));
        map.insert(
            QStringLiteral("source"),
            spec.source == CardSource::Mod ? QStringLiteral("mod") : QStringLiteral("builtin"));
        map.insert(QStringLiteral("qmlUrl"), QString::fromStdString(spec.qml_url));
        map.insert(QStringLiteral("implementedInM3"), spec.implemented_in_m3);
        map.insert(QStringLiteral("minCols"), spec.min_cols);
        map.insert(QStringLiteral("minRows"), spec.min_rows);
        map.insert(QStringLiteral("defaultCols"), spec.default_cols);
        map.insert(QStringLiteral("defaultRows"), spec.default_rows);
        map.insert(QStringLiteral("minNormW"), spec.min_norm_w);
        map.insert(QStringLiteral("minNormH"), spec.min_norm_h);
        return map;
    }

    void sync_models() {
        const auto& grid_list = current_grid_items();
        std::vector<GridLayoutModel::Entry> g_entries;
        g_entries.reserve(grid_list.size());
        for (const auto& item : grid_list) {
            const auto* spec = catalog_.find(item.id);
            if (spec == nullptr) {
                continue;
            }
            GridLayoutModel::Entry e{};
            e.id = item.id;
            e.card_id = QString::fromStdString(item.id);
            e.title =
                QString::fromUtf8(spec->title.data(), static_cast<qsizetype>(spec->title.size()));
            e.description = QString::fromUtf8(
                spec->description.data(), static_cast<qsizetype>(spec->description.size()));
            e.source =
                spec->source == CardSource::Mod ? QStringLiteral("mod") : QStringLiteral("builtin");
            e.qml_url = QString::fromStdString(spec->qml_url);
            e.implemented_in_m3 = spec->implemented_in_m3;
            e.min_cols = spec->min_cols;
            e.min_rows = spec->min_rows;
            e.col = item.rect.col;
            e.row = item.rect.row;
            e.col_span = item.rect.col_span;
            e.row_span = item.rect.row_span;
            e.displaced = grid_displaced_set_.contains(item.id);
            g_entries.push_back(std::move(e));
        }
        grid_model_.sync(g_entries);

        const auto& hud_list = current_hud_items();
        std::vector<HudLayoutModel::Entry> h_entries;
        h_entries.reserve(hud_list.size());
        for (const auto& item : hud_list) {
            const auto* spec = catalog_.find(item.id);
            if (spec == nullptr) {
                continue;
            }
            HudLayoutModel::Entry e{};
            e.id = item.id;
            e.card_id = QString::fromStdString(item.id);
            e.title =
                QString::fromUtf8(spec->title.data(), static_cast<qsizetype>(spec->title.size()));
            e.description = QString::fromUtf8(
                spec->description.data(), static_cast<qsizetype>(spec->description.size()));
            e.source =
                spec->source == CardSource::Mod ? QStringLiteral("mod") : QStringLiteral("builtin");
            e.qml_url = QString::fromStdString(spec->qml_url);
            e.implemented_in_m3 = spec->implemented_in_m3;
            e.min_norm_w = spec->min_norm_w;
            e.min_norm_h = spec->min_norm_h;
            e.x = item.x;
            e.y = item.y;
            e.w = item.w;
            e.h = item.h;
            e.opacity = item.opacity;
            e.selected = (selected_hud_id_ == e.card_id);
            h_entries.push_back(std::move(e));
        }
        hud_model_.sync(h_entries);

        QVariantList avail;
        for (const auto& spec : catalog_.cards()) {
            if (!spec.supports(canvas_mode_)) {
                continue;
            }
            const bool placed = canvas_mode_ == CanvasMode::Grid
                                  ? (detail::find_grid_item(grid_list, spec.id) != nullptr)
                                  : (find_hud_item_const(hud_list, spec.id) != nullptr);
            if (!placed) {
                avail.append(card_spec_to_map(spec));
            }
        }
        available_cards_qml_ = std::move(avail);
    }

    CardCatalog catalog_;
    std::string client_config_path_;
    std::string layout_path_;

    CanvasMode canvas_mode_{CanvasMode::Grid};
    QString window_mode_{QStringLiteral("windowed")};
    CollisionMode collision_mode_{CollisionMode::Push};
    int video_rotation_deg_{0};

    std::vector<GridItem> active_grid_;
    std::vector<HudItem> active_hud_;
    std::vector<GridItem> draft_grid_;
    std::vector<HudItem> draft_hud_;
    QJsonArray unknown_grid_items_;
    QJsonArray unknown_hud_items_;

    GridLayoutModel grid_model_;
    HudLayoutModel hud_model_;
    QVariantList available_cards_qml_;

    bool editing_{false};
    bool dirty_{false};

    bool grid_drag_active_{false};
    QString grid_dragging_id_;
    DragKind grid_drag_kind_{DragKind::Move};
    GridRect grid_drag_orig_rect_{};
    std::vector<GridItem> grid_drag_orig_layout_;
    std::optional<GridRect> grid_drag_last_cand_;
    std::optional<GridPoint> grid_drag_last_ptr_;
    GridSolveResult grid_drag_result_;
    bool grid_ghost_valid_{true};
    QVariantMap grid_ghost_rect_qml_;
    std::unordered_set<std::string> grid_displaced_set_;

    QString selected_hud_id_;
    bool hud_drag_active_{false};
    DragKind hud_drag_kind_{DragKind::Move};
    HudItem hud_drag_orig_item_{};
    QVariantList snap_guides_qml_;
};

} // namespace terminal::ui::layout
