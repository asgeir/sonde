/// @file widgetsintegration.cpp
/// @brief GuiIntegration for Qt Widgets.

#include <sonde/guiintegration.h>
#include <sonde/widgetsintegration.h>

#include <sonde/objecttree.h>

#include "clickpoint_p.h"
#include "extravalues_p.h"
#include "shownactions_p.h"
#include "graphicsitems_p.h"
#include "handoverpanel_p.h"
#include "showntext_p.h"
#include "windoweventsource_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QMetaEnum>
#include <QtGui/QScreen>
#include <QtGui/QTextDocument>
#include <QtGui/QWindow>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QGraphicsOpacityEffect>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOptionButton>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLayout>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScroller>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTableView>
#include <QtWidgets/QTreeView>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <optional>
#include <utility>

namespace Sonde {

namespace {

/// @brief The top-level widget shown in @p window, or nullptr.
QWidget *widgetForWindow(const QWindow *window)
{
    if (!window)
        return nullptr;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        if (w->windowHandle() == window)
            return w;
    }
    return nullptr;
}

/// @brief How many QGraphicsProxyWidgets deep shownIn() follows a widget (a view in a proxy in
///        a view ...).
constexpr int kMaxProxyDepth = 8;

/// @brief Where @p rect, in @p w's coordinates, is shown.
/// @details A widget's top-level widget is usually shown in its own window. One embedded in
///          a scene with a QGraphicsProxyWidget isn't: its own window, if it has one, is never
///          shown. The rectangle is mapped through the proxy into the scene, and from there to
///          the first visible view that shows it, or else the first visible view; and on, if
///          that view is itself in a proxy.
/// @param w The widget @p rect is in.
/// @param rect A rectangle in @p w's coordinates.
/// @param why Set to why, when it isn't shown.
/// @return The window and the rectangle in its coordinates; a null window if it isn't shown.
ScreenRect shownIn(const QWidget *w, const QRectF &rect, QString *why)
{
    QRectF r = rect;
    for (int depth = 0; depth <= kMaxProxyDepth; ++depth) {
        const QWidget *top = w->window();
        r.translate(QPointF(w->mapTo(top, QPoint(0, 0))));
        const QGraphicsProxyWidget *proxy = top->graphicsProxyWidget();
        if (!proxy) {
            if (!top->windowHandle())
                *why = QStringLiteral("%1 has no window yet").arg(ObjectTree::describeBrief(w));
            return { top->windowHandle(), r };
        }
        if (!proxy->isVisible() || !proxy->scene()) {
            *why = QStringLiteral("%1 is in a hidden graphics item")
                           .arg(ObjectTree::describeBrief(w));
            return { };
        }
        const QRectF inScene =
                proxy->mapRectToScene(r.translated(proxy->subWidgetRect(top).topLeft()));
        const QGraphicsView *shownBy = nullptr;
        QRectF inView;
        const auto views = proxy->scene()->views();
        for (const QGraphicsView *view : views) {
            if (!view->isVisible())
                continue;
            const QRectF mapped = view->viewportTransform().mapRect(inScene);
            const bool shows = mapped.intersects(QRectF(view->viewport()->rect()));
            if (!shownBy || shows) {
                shownBy = view;
                inView = mapped;
            }
            if (shows)
                break;
        }
        if (!shownBy) {
            *why = QStringLiteral("%1 is in a graphics scene no visible view shows")
                           .arg(ObjectTree::describeBrief(w));
            return { };
        }
        w = shownBy->viewport();
        r = inView;
    }
    *why = QStringLiteral("%1 is in graphics proxies nested more than %2 deep")
                   .arg(ObjectTree::describeBrief(w))
                   .arg(kMaxProxyDepth);
    return { };
}

/// @brief {"width": w, "height": h}.
QJsonObject sizeJson(const QSize &s)
{
    return { { QStringLiteral("width"), s.width() }, { QStringLiteral("height"), s.height() } };
}

/// @brief {"x", "y", "width", "height"}.
QJsonObject rectJson(const QRect &r)
{
    return { { QStringLiteral("x"), r.x() },
             { QStringLiteral("y"), r.y() },
             { QStringLiteral("width"), r.width() },
             { QStringLiteral("height"), r.height() } };
}

/// @brief A QSizePolicy::Policy by name, e.g. "Expanding".
QString policyName(QSizePolicy::Policy p)
{
    return QString::fromLatin1(QMetaEnum::fromType<QSizePolicy::Policy>().valueToKey(p));
}

/// @brief The layout facts of @p layout: class, margins, spacing, item count.
QJsonObject layoutJson(const QLayout *layout)
{
    const QMargins m = layout->contentsMargins();
    return { { QStringLiteral("object"), ObjectTree::describeBrief(layout) },
             { QStringLiteral("margins"), QJsonArray{ m.left(), m.top(), m.right(), m.bottom() } },
             { QStringLiteral("spacing"), layout->spacing() },
             { QStringLiteral("items"), layout->count() },
             { QStringLiteral("sizeConstraint"),
               QString::fromLatin1(QMetaEnum::fromType<QLayout::SizeConstraint>().valueToKey(
                       layout->sizeConstraint())) } };
}

/// @brief The layout that holds @p w: @p layout or one nested in it, at any depth, or null.
const QLayout *layoutHolding(const QLayout *layout, const QWidget *w)
{
    if (layout->indexOf(w) >= 0)
        return layout;
    for (int i = 0; i < layout->count(); ++i) {
        const QLayout *child = layout->itemAt(i)->layout();
        if (!child)
            continue;
        if (const QLayout *found = layoutHolding(child, w))
            return found;
    }
    return nullptr;
}

/// @brief The most widgets siblingsAbove() lists.
constexpr qsizetype kMaxDrawnOver = 10;

/// @brief Whether @p w is a child widget drawn in its window (not a window of its own, nor
///        a native child window, which are out of scope), and visible.
bool drawnInWindow(const QWidget *w)
{
    // Sonde's hand-over panel is drawn over the window, but it isn't the application's.
    return !w->isWindow() && !w->testAttribute(Qt::WA_NativeWindow) && w->isVisible()
            && !w->property("sondeHandoverPanel").toBool();
}

/// @brief Widgets drawn over a widget, without repeats, at most kMaxDrawnOver.
struct DrawnOver
{
    const QWidget *top = nullptr; ///< The window both are drawn in.
    QRect mine; ///< The widget's visible rectangle in window coordinates.
    QStringList found; ///< The widgets, described, in the order found.

    /// @brief Adds @p w; @return whether there is room for more.
    bool add(const QWidget *w)
    {
        const QString described = ObjectTree::describe(w);
        if (!found.contains(described))
            found.append(described);
        return found.size() < kMaxDrawnOver;
    }
    /// @brief Adds @p w and the widgets below it that draw over the widget, each where its
    ///        ancestors let it be seen: a widget is cut off at its parent's bounds, so
    ///        @p shown is what its parent leaves visible, in window coordinates.
    ///        @return whether there is room for more.
    bool addSubtree(const QWidget *w, const QRect &shown)
    {
        if (!drawnInWindow(w))
            return true;
        const QRect visible = QRect(w->mapTo(top, QPoint(0, 0)), w->size()) & shown;
        if (!visible.intersects(mine))
            return true; // nothing below it can reach the widget either
        if (!add(w))
            return false;
        const QObjectList &kids = w->children(); // in stacking order, bottom first
        return std::all_of(kids.begin(), kids.end(), [this, &visible](const QObject *o) {
            const auto *child = qobject_cast<const QWidget *>(o);
            return !child || addSubtree(child, visible);
        });
    }
};

/// @brief Visible widgets drawn over @p w that overlap it (they get its clicks there): its
///        later siblings, and the widgets in the subtrees stacked after any of its ancestors
///        in the same window, such as a panel laid over the form it is in (at most
///        kMaxDrawnOver). Windows of their own and native child windows are left out.
QJsonArray siblingsAbove(const QWidget *w)
{
    const QWidget *top = w->window();
    // The part of the widget its ancestors leave visible.
    QRect mine(w->mapTo(top, QPoint(0, 0)), w->size());
    for (const QWidget *a = w->parentWidget(); a && a != top; a = a->parentWidget())
        mine &= QRect(a->mapTo(top, QPoint(0, 0)), a->size());
    DrawnOver over{ top, mine & top->rect(), { } };
    if (over.mine.isEmpty())
        return { };
    for (const QWidget *node = w; node != top && node->parentWidget();
         node = node->parentWidget()) {
        const QWidget *parent = node->parentWidget();
        const QRect parentShown = parent == top
                ? top->rect()
                : QRect(parent->mapTo(top, QPoint(0, 0)), parent->size());
        bool after = false;
        for (const QObject *o : parent->children()) { // in stacking order, bottom first
            if (o == node) {
                after = true;
                continue;
            }
            const auto *sibling = qobject_cast<const QWidget *>(o);
            if (after && sibling && !over.addSubtree(sibling, parentShown))
                return QJsonArray::fromStringList(over.found);
        }
    }
    return QJsonArray::fromStringList(over.found);
}

/// @brief "held at its minimum width (20)": the note for @p w held at the @p limit size in
///        @p held, which says which of the width and height are; empty if neither is.
QString heldNote(const char *limit, const QSize &size, const std::pair<bool, bool> &held)
{
    const QString kind = QString::fromLatin1(limit);
    if (held.first && held.second) {
        return QStringLiteral("held at its %1Size (%2x%3)")
                .arg(kind)
                .arg(size.width())
                .arg(size.height());
    }
    if (held.first)
        return QStringLiteral("held at its %1 width (%2)").arg(kind).arg(size.width());
    if (held.second)
        return QStringLiteral("held at its %1 height (%2)").arg(kind).arg(size.height());
    return { };
}

/// @brief What set @p w's minimum (@p minimum) or maximum size, in @p dimension ("Width",
///        "Height" or "Size"): its own layout, by its size constraint, or the widget itself, as
///        QLayout::activate() sets a limit only so.
QString limitSetBy(const QWidget *w, bool minimum, const QString &dimension)
{
    const QLayout *layout = w->layout();
    const QLayout::SizeConstraint c = layout ? layout->sizeConstraint() : QLayout::SetNoConstraint;
    const bool byConstraint = c == QLayout::SetFixedSize || c == QLayout::SetMinAndMaxSize
            || c == (minimum ? QLayout::SetMinimumSize : QLayout::SetMaximumSize);
    if (byConstraint)
        return QStringLiteral(", set by its own layout's sizeConstraint");
    if (minimum && layout && c == QLayout::SetDefaultConstraint && w->isWindow())
        return QStringLiteral(", set by its own layout, as it is a window, or on the window");
    return QStringLiteral(", set on the widget, not by a layout: set%1%2(), setFixed%2() or a "
                          ".ui file")
            .arg(minimum ? QStringLiteral("Minimum") : QStringLiteral("Maximum"), dimension);
}

/// @brief The dimension @p held names, for a setter: "Width", "Height" or "Size".
QString dimensionOf(const std::pair<bool, bool> &held)
{
    if (held.first && held.second)
        return QStringLiteral("Size");
    return held.first ? QStringLiteral("Width") : QStringLiteral("Height");
}

/// @brief Notes that explain a widget's size: limits it is held at, a size below its minimum hint.
QJsonArray sizeNotes(const QWidget *w)
{
    QJsonArray notes;
    const QSize size = w->size();
    const QSize minHint = w->minimumSizeHint();
    if (minHint.isValid() && (size.width() < minHint.width() || size.height() < minHint.height())) {
        notes.append(
                QStringLiteral("smaller than its minimumSizeHint: its contents may be cut off"));
    }
    // Each dimension on its own: a widget held in one only is free in the other.
    const QSize max = w->maximumSize();
    const std::pair<bool, bool> heldMax{
        max.width() < QWIDGETSIZE_MAX && size.width() >= max.width(),
        max.height() < QWIDGETSIZE_MAX && size.height() >= max.height()
    };
    if (const QString note = heldNote("maximum", max, heldMax); !note.isEmpty())
        notes.append(note + limitSetBy(w, false, dimensionOf(heldMax)));
    const QSize min = w->minimumSize();
    const std::pair<bool, bool> heldMin{ min.width() > 0 && size.width() <= min.width(),
                                         min.height() > 0 && size.height() <= min.height() };
    if (const QString note = heldNote("minimum", min, heldMin); !note.isEmpty())
        notes.append(note + limitSetBy(w, true, dimensionOf(heldMin)));
    if (!w->isVisible()) {
        notes.append(w->isHidden() ? QStringLiteral("hidden")
                                   : QStringLiteral("not visible: a parent is hidden"));
    } else if (w->visibleRegion().isEmpty()) {
        notes.append(
                QStringLiteral("visible, but entirely clipped or covered (no visible region)"));
    }
    if (!siblingsAbove(w).isEmpty())
        notes.append(QStringLiteral("overlapped by widgets stacked above it (see siblingsAbove)"));
    if (!w->sizeHint().isValid()) {
        notes.append(QStringLiteral("no size hint (-1): neither its class nor a layout of its own "
                                    "says how big it wants to be"));
    }
    return notes;
}

/// @brief The header of @p view for @p orientation: a QTreeView's for columns, a
///        QTableView's either, or nullptr.
QHeaderView *headerOf(QAbstractItemView *view, Qt::Orientation orientation)
{
    if (const auto *tree = qobject_cast<QTreeView *>(view))
        return orientation == Qt::Horizontal ? tree->header() : nullptr;
    if (const auto *table = qobject_cast<QTableView *>(view))
        return orientation == Qt::Horizontal ? table->horizontalHeader() : table->verticalHeader();
    return nullptr;
}

/// @brief GuiIntegration for QWidget-based windows.
class WidgetsIntegration : public GuiIntegration
{
public:
    QString name() const override { return QStringLiteral("widgets"); }

    Expected<QImage> grabWindow(QWindow *window) override
    {
        QWidget *w = widgetForWindow(window);
        if (!w)
            return notHandled();
        return w->grab().toImage();
    }

    Expected<ScreenRect> objectGeometry(QObject *object) override
    {
        // A Graphics View item, or a stand-in for one (design 0052).
        if (const auto in = Graphics::viewportGeometry(object)) {
            if (!in->viewport)
                return failure(in->why);
            QString why;
            const ScreenRect shown = shownIn(in->viewport, in->rect, &why);
            if (!shown.window)
                return failure(why);
            return shown;
        }
        // An action in an open menu or a menu bar: its entry there. A tool bar's button is
        // a widget of its own, which input_click finds from the action.
        if (auto *action = qobject_cast<QAction *>(object)) {
            if (const auto entry = menuEntry(action))
                return *entry;
            return notHandled();
        }
        const auto *w = qobject_cast<QWidget *>(object);
        if (!w)
            return notHandled();
        if (!w->isVisible())
            return failure(QStringLiteral("%1 is hidden").arg(ObjectTree::describeBrief(w)));
        QString why;
        const ScreenRect shown = shownIn(w, QRectF(w->rect()), &why);
        if (!shown.window)
            return failure(why);
        return shown;
    }

    /// @brief Where @p action is shown as an entry of a visible menu or menu bar: the first
    ///        such entry, or nothing.
    static std::optional<ScreenRect> menuEntry(QAction *action)
    {
        if (!action->isVisible() || action->isSeparator())
            return std::nullopt;
        for (QObject *o : action->associatedObjects()) {
            QRect rect;
            const QWidget *shownBy = nullptr;
            if (const auto *menu = qobject_cast<const QMenu *>(o); menu && menu->isVisible()) {
                rect = menu->actionGeometry(action);
                shownBy = menu;
            } else if (const auto *bar = qobject_cast<const QMenuBar *>(o);
                       bar && bar->isVisible()) {
                rect = bar->actionGeometry(action);
                shownBy = bar;
            }
            if (!shownBy || rect.isEmpty())
                continue;
            QString why;
            const ScreenRect shown = shownIn(shownBy, QRectF(rect), &why);
            if (shown.window)
                return shown;
        }
        return std::nullopt;
    }

    Expected<QObject *> createHandoverPanel(QWindow *window, QObject *state) override
    {
        QWidget *top = widgetForWindow(window);
        if (!top)
            return notHandled();
        QObject *panel = createHandoverPanelWidget(top, state);
        if (!panel)
            return failure(QStringLiteral("The hand-over panel's state isn't Sonde's"));
        return panel;
    }

    Expected<QObject *> objectForWindow(QWindow *window) override
    {
        if (QWidget *w = widgetForWindow(window))
            return w;
        return notHandled();
    }

    Expected<QObject *> objectAt(QWindow *window, const QPointF &pos) override
    {
        QWidget *top = widgetForWindow(window);
        if (!top)
            return notHandled();
        // What is under Sonde's hand-over panel, not the panel (design 0048): childAt()
        // passes over a widget that is transparent for mouse events.
        QList<QWidget *> panels;
        for (QWidget *w : top->findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
            if (w->property("sondeHandoverPanel").toBool()
                && !w->testAttribute(Qt::WA_TransparentForMouseEvents)) {
                panels << w;
                w->setAttribute(Qt::WA_TransparentForMouseEvents);
            }
        }
        QWidget *child = top->childAt(pos.toPoint());
        for (QWidget *w : std::as_const(panels))
            w->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        // In a Graphics View, the item under the point (design 0052).
        if (child) {
            if (auto *view = qobject_cast<QGraphicsView *>(child->parentWidget());
                view && view->viewport() == child) {
                const QObjectList items =
                        Graphics::objectsAt(view, QPointF(child->mapFrom(top, pos.toPoint())));
                if (!items.isEmpty())
                    return items.first();
            }
        }
        return child ? child : top;
    }

    Expected<FocusStep> focusBelow(QObject *focus) override
    {
        if (const auto step = Graphics::focusBelow(focus))
            return *step;
        return notHandled();
    }

    Expected<QObjectList> hoverAt(QWindow *window, const QPointF &pos) override
    {
        const QWidget *top = widgetForWindow(window);
        if (!top)
            return notHandled();
        const QWidget *child = top->childAt(pos.toPoint());
        auto *view = child ? qobject_cast<QGraphicsView *>(child->parentWidget()) : nullptr;
        if (!view || view->viewport() != child)
            return notHandled();
        return Graphics::hoverAt(view, QPointF(child->mapFrom(top, pos.toPoint())));
    }

    Expected<QString> hoverBlocker(QWindow *window, const QPointF &pos) override
    {
        const QWidget *top = widgetForWindow(window);
        // While a popup is open, or a widget has grabbed the mouse, it takes the mouse,
        // wherever the pointer is: over a window of Qt Quick's too.
        if (const QWidget *popup = QApplication::activePopupWidget();
            popup && popup->window() != top) {
            return QStringLiteral("the popup %1 is open, and takes the mouse")
                    .arg(ObjectTree::describeBrief(popup));
        }
        const QWidget *child = top ? top->childAt(pos.toPoint()) : nullptr;
        if (const QWidget *grabber = QWidget::mouseGrabber(); grabber && grabber != child) {
            return QStringLiteral("%1 has grabbed the mouse")
                    .arg(ObjectTree::describeBrief(grabber));
        }
        if (!top)
            return notHandled();
        // While an item holds the mouse, its scene sends moves to it and does no hover.
        auto *view = child ? qobject_cast<QGraphicsView *>(child->parentWidget()) : nullptr;
        if (view && view->viewport() == child && view->scene()) {
            if (QGraphicsItem *item = view->scene()->mouseGrabberItem()) {
                return QStringLiteral("%1 has grabbed the mouse in %2")
                        .arg(ObjectTree::describeBrief(Graphics::objectFor(view, item)),
                             ObjectTree::describeBrief(view->scene()));
            }
        }
        return QString();
    }

    Expected<QObjectList> objectsAt(QWindow *window, const QPointF &pos) override
    {
        const QWidget *top = widgetForWindow(window);
        if (!top)
            return notHandled();
        const QWidget *child = top->childAt(pos.toPoint());
        auto *view = child ? qobject_cast<QGraphicsView *>(child->parentWidget()) : nullptr;
        if (!view || view->viewport() != child)
            return notHandled();
        return Graphics::objectsAt(view, QPointF(child->mapFrom(top, pos.toPoint())));
    }

    Expected<QAbstractItemModel *> model(QObject *object) override
    {
        if (const auto *view = qobject_cast<QAbstractItemView *>(object))
            return view->model();
        if (const auto *combo = qobject_cast<QComboBox *>(object))
            return combo->model();
        return notHandled();
    }

    Expected<ScreenRect> cellGeometry(QObject *object, const QModelIndex &index,
                                      ScrollToCell scroll) override
    {
        auto *view = qobject_cast<QAbstractItemView *>(object);
        if (!view)
            return notHandled();
        if (!index.isValid() || index.model() != view->model()) {
            return failure(QStringLiteral("The cell isn't in the model %1 shows")
                                   .arg(ObjectTree::describeBrief(view)));
        }
        if (!view->isVisible())
            return failure(QStringLiteral("%1 is hidden").arg(ObjectTree::describeBrief(view)));
        if (scroll == ScrollToCell::Yes)
            view->scrollTo(index);
        const QRect cell = view->visualRect(index).intersected(view->viewport()->rect());
        if (cell.isEmpty()) {
            return failure(QStringLiteral("%1 doesn't show the cell (collapsed, filtered out, or "
                                          "scrolled away)")
                                   .arg(ObjectTree::describeBrief(view)));
        }
        QString why;
        const ScreenRect shown = shownIn(view->viewport(), QRectF(cell), &why);
        if (!shown.window)
            return failure(why);
        return shown;
    }

    Expected<bool> isExpanded(QObject *object, const QModelIndex &index) override
    {
        const auto *view = qobject_cast<QTreeView *>(object);
        if (!view)
            return notHandled();
        return view->isExpanded(index);
    }

    Expected<ScreenRect> headerGeometry(QObject *object, Qt::Orientation orientation, int section,
                                        ScrollToCell scroll) override
    {
        auto *view = qobject_cast<QAbstractItemView *>(object);
        if (!view)
            return notHandled();
        const QHeaderView *header = headerOf(view, orientation);
        if (!header || !header->isVisible()) {
            return failure(QStringLiteral("%1 shows no %2 header")
                                   .arg(ObjectTree::describeBrief(view),
                                        orientation == Qt::Horizontal ? QStringLiteral("column")
                                                                      : QStringLiteral("row")));
        }
        const QAbstractItemModel *model = view->model();
        const int count = orientation == Qt::Horizontal ? model->columnCount(view->rootIndex())
                                                        : model->rowCount(view->rootIndex());
        if (section < 0 || section >= count) {
            return failure(QStringLiteral("There is no section %1: the header has %2")
                                   .arg(section)
                                   .arg(count));
        }
        if (header->isSectionHidden(section)) {
            return failure(QStringLiteral("Section %1 of %2 is hidden")
                                   .arg(section)
                                   .arg(ObjectTree::describeBrief(header)));
        }
        if (scroll == ScrollToCell::Yes) {
            const QModelIndex any = orientation == Qt::Horizontal
                    ? model->index(0, section, view->rootIndex())
                    : model->index(section, 0, view->rootIndex());
            if (any.isValid())
                view->scrollTo(any);
        }
        const int start = header->sectionViewportPosition(section);
        const int size = header->sectionSize(section);
        const QRect rect = orientation == Qt::Horizontal ? QRect(start, 0, size, header->height())
                                                         : QRect(0, start, header->width(), size);
        const QRect shown = rect.intersected(header->viewport()->rect());
        if (shown.isEmpty()) {
            return failure(QStringLiteral("Section %1 of %2 is scrolled away")
                                   .arg(section)
                                   .arg(ObjectTree::describeBrief(header)));
        }
        QString why;
        const ScreenRect where = shownIn(header->viewport(), QRectF(shown), &why);
        if (!where.window)
            return failure(why);
        return where;
    }

    Expected<QJsonObject> layoutInfo(QObject *object) override
    {
        const auto *w = qobject_cast<QWidget *>(object);
        if (!w)
            return notHandled();
        const QSizePolicy p = w->sizePolicy();
        QJsonObject info{
            { QStringLiteral("geometry"), rectJson(w->geometry()) },
            { QStringLiteral("sizeHint"), sizeJson(w->sizeHint()) },
            { QStringLiteral("minimumSizeHint"), sizeJson(w->minimumSizeHint()) },
            { QStringLiteral("minimumSize"), sizeJson(w->minimumSize()) },
            { QStringLiteral("maximumSize"), sizeJson(w->maximumSize()) },
            { QStringLiteral("sizePolicy"),
              QJsonObject{ { QStringLiteral("horizontal"), policyName(p.horizontalPolicy()) },
                           { QStringLiteral("vertical"), policyName(p.verticalPolicy()) },
                           { QStringLiteral("horizontalStretch"), p.horizontalStretch() },
                           { QStringLiteral("verticalStretch"), p.verticalStretch() } } },
            { QStringLiteral("visibleRegion"), rectJson(w->visibleRegion().boundingRect()) },
            { QStringLiteral("siblingsAbove"), siblingsAbove(w) },
            { QStringLiteral("notes"), sizeNotes(w) },
        };
        if (const QWidget *parent = w->parentWidget(); parent && parent->layout()) {
            // QLayout::indexOf() doesn't look in child layouts: find the one that holds w.
            const QLayout *holder = layoutHolding(parent->layout(), w);
            QJsonObject in = layoutJson(holder ? holder : parent->layout());
            const int at = holder ? holder->indexOf(w) : -1;
            in.insert(QStringLiteral("index"), at);
            if (at < 0) {
                in.insert(QStringLiteral("note"),
                          QStringLiteral("this widget is not managed by its parent's layout"));
            }
            info.insert(QStringLiteral("inLayout"), in);
        }
        if (const QLayout *own = w->layout())
            info.insert(QStringLiteral("layout"), layoutJson(own));
        return info;
    }
    Expected<OverflowFacts> overflowFacts(QObject *object) override
    {
        const auto *w = qobject_cast<QWidget *>(object);
        if (!w)
            return notHandled();
        OverflowFacts facts;
        facts.clips = true; // a widget never draws outside its parent
        if (const auto *area = qobject_cast<QScrollArea *>(w->parentWidget());
            area && area->viewport() == w) {
            facts.scrolledContent = area->widget();
        }
        return facts;
    }

    QList<OpenPopup> openPopups(QObject *root) override
    {
        const QWidget *rootWidget = qobject_cast<QWidget *>(root);
        if (!rootWidget)
            rootWidget = widgetForWindow(qobject_cast<QWindow *>(root));
        if (!rootWidget)
            return { };
        QList<OpenPopup> popups;
        const auto tops = QApplication::topLevelWidgets();
        for (QWidget *top : tops) {
            const Qt::WindowType type = top->windowType();
            if (!top->isVisible() || (type != Qt::Popup && type != Qt::ToolTip))
                continue;
            QWidget *opener = top->parentWidget();
            if (!opener || (opener != rootWidget && !rootWidget->isAncestorOf(opener)))
                continue;
            const QScreen *screen = top->screen();
            if (!screen)
                continue;
            popups << OpenPopup{ top,
                                 opener,
                                 QRectF(top->frameGeometry()),
                                 QRectF(screen->availableGeometry()),
                                 QStringLiteral("the screen"),
                                 top->windowHandle() };
        }
        return popups;
    }

    QObjectList movingViews(QWindow *window) override
    {
        // Kinetic scrolling (QScroller); plain widget views don't scroll on their own.
        QObjectList moving;
        const auto scrollers = QScroller::activeScrollers();
        for (const QScroller *s : scrollers) {
            const auto *w = qobject_cast<const QWidget *>(s->target());
            if (w && s->state() != QScroller::Inactive && w->window()->windowHandle() == window)
                moving << s->target();
        }
        return moving;
    }
};

} // namespace

namespace {

/// @brief Where a click activates a QCheckBox or QRadioButton, if not at its centre: the
///        style's click area, its box and label. A box wider than its label ignores a click
///        past the label's end, and its centre is often there.
std::optional<QPointF> checkableClickPoint(QObject *object)
{
    const auto *button = qobject_cast<const QAbstractButton *>(object);
    const bool checkBox = qobject_cast<const QCheckBox *>(object) != nullptr;
    if (!button || (!checkBox && !qobject_cast<const QRadioButton *>(object)))
        return std::nullopt;
    QStyleOptionButton option;
    option.initFrom(button);
    option.text = button->text();
    option.icon = button->icon();
    option.iconSize = button->iconSize();
    const QRect area = button->style()->subElementRect(checkBox ? QStyle::SE_CheckBoxClickRect
                                                                : QStyle::SE_RadioButtonClickRect,
                                                       &option, button);
    if (area.isEmpty() || area.contains(button->rect().center()))
        return std::nullopt;
    return QRectF(area).center();
}

/// @brief Whether @p w or an ancestor has a QGraphicsOpacityEffect at 0.
bool transparent(const QWidget *w)
{
    for (; w; w = w->parentWidget()) {
        const auto *effect = qobject_cast<const QGraphicsOpacityEffect *>(w->graphicsEffect());
        if (effect && effect->isEnabled() && effect->opacity() <= 0)
            return true;
    }
    return false;
}

/// @brief Where a QLabel's text is drawn, in its own coordinates: plain text measured, rich
///        text its contents. An empty rectangle if it has no text.
QRect labelText(const QLabel *label)
{
    const QString text = label->text();
    if (text.isEmpty())
        return { };
    const int m = label->margin();
    const QRect contents = label->contentsRect().adjusted(m, m, -m, -m);
    const bool rich = label->textFormat() == Qt::RichText
            || (label->textFormat() == Qt::AutoText && Qt::mightBeRichText(text));
    if (rich)
        return contents;
    Qt::Alignment flags = label->alignment();
    if (label->wordWrap())
        flags |= Qt::Alignment(Qt::TextWordWrap);
    return label->style()->itemTextRect(label->fontMetrics(), contents,
                                        static_cast<int>(flags.toInt()), label->isEnabled(), text);
}

/// @brief Whether @p w is a field, editor or button with text (or a placeholder) to show.
bool hasText(const QWidget *w)
{
    if (const auto *edit = qobject_cast<const QLineEdit *>(w))
        return !edit->text().isEmpty() || !edit->placeholderText().isEmpty();
    if (const auto *textEdit = qobject_cast<const QTextEdit *>(w))
        return !textEdit->document()->isEmpty() || !textEdit->placeholderText().isEmpty();
    if (const auto *plain = qobject_cast<const QPlainTextEdit *>(w))
        return !plain->document()->isEmpty() || !plain->placeholderText().isEmpty();
    if (const auto *button = qobject_cast<const QAbstractButton *>(w))
        return !button->text().isEmpty();
    return false;
}

/// @brief Where a widget that shows text draws it, in its window's coordinates: a QLabel's
///        text, and the whole of a QLineEdit, QTextEdit, QPlainTextEdit or QAbstractButton
///        that has text.
std::optional<QRectF> widgetText(QObject *object)
{
    const auto *w = qobject_cast<const QWidget *>(object);
    if (!w || !w->isVisible() || transparent(w))
        return std::nullopt;
    QRect r;
    if (const auto *label = qobject_cast<const QLabel *>(w)) {
        r = labelText(label) & w->rect();
    } else if (hasText(w)) {
        r = w->rect();
    }
    if (r.isEmpty())
        return std::nullopt;
    return QRectF(r.translated(w->mapTo(w->window(), QPoint(0, 0))));
}

} // namespace

namespace {

/// @brief The actions @p object shows, if it is a widget: a menu's entries, a tool bar's
///        buttons, a window's shortcuts.
QObjectList shownActions(const QObject *object)
{
    QObjectList list;
    if (const auto *widget = qobject_cast<const QWidget *>(object)) {
        const QList<QAction *> actions = widget->actions();
        list.reserve(actions.size());
        for (QAction *a : actions)
            list << a;
    }
    return list;
}

/// @brief Most tabs object_inspect lists for one tab bar.
constexpr int kMaxTabsListed = 50;

/// @brief object_inspect's lines for a QTabBar: each tab's text and where it is, in the
///        window coordinates the input tools take, since tabs aren't objects (design 0099).
QStringList tabLines(const QObject *object)
{
    const auto *bar = qobject_cast<const QTabBar *>(object);
    if (!bar)
        return { };
    QStringList lines;
    const QWidget *top = bar->window();
    for (int i = 0; i < qMin(bar->count(), kMaxTabsListed); ++i) {
        const QRect r = bar->tabRect(i);
        const QPoint at = bar->mapTo(top, r.topLeft());
        const QPoint centre = bar->mapTo(top, r.center());
        QString line = QStringLiteral("tab %1: \"%2\", centre (%3, %4), rect (%5, %6, %7x%8)")
                               .arg(i)
                               .arg(bar->tabText(i))
                               .arg(centre.x())
                               .arg(centre.y())
                               .arg(at.x())
                               .arg(at.y())
                               .arg(r.width())
                               .arg(r.height());
        if (!bar->isTabVisible(i)) {
            line += QStringLiteral(", hidden");
        } else if (!r.intersects(bar->rect())) {
            line += QStringLiteral(", scrolled out of sight");
        }
        if (i == bar->currentIndex())
            line += QStringLiteral(", current");
        lines << line;
    }
    if (bar->count() > kMaxTabsListed)
        lines << QStringLiteral("tabs: %1 more not listed").arg(bar->count() - kMaxTabsListed);
    if (!lines.isEmpty())
        lines.prepend(QStringLiteral("tabs (window coordinates): %1").arg(bar->count()));
    return lines;
}

/// @brief Most header sections sectionLines() lists.
constexpr int kMaxSectionsListed = 50;

/// @brief A QHeaderView's sections in the order shown, with where each is in window
///        coordinates, for object_inspect: they aren't objects, and a click on one sorts
///        or selects (design 0099's tabs, for headers).
QStringList sectionLines(const QObject *object)
{
    const auto *header = qobject_cast<const QHeaderView *>(object);
    if (!header || !header->model())
        return { };
    const bool horizontal = header->orientation() == Qt::Horizontal;
    const QWidget *top = header->window();
    const QWidget *viewport = header->viewport();
    const QString kind = horizontal ? QStringLiteral("column") : QStringLiteral("row");
    QStringList lines;
    const int count = header->count();
    for (int visual = 0; visual < qMin(count, kMaxSectionsListed); ++visual) {
        const int logical = header->logicalIndex(visual);
        const int pos = header->sectionViewportPosition(logical);
        const int size = header->sectionSize(logical);
        const QRect r = horizontal ? QRect(pos, 0, size, viewport->height())
                                   : QRect(0, pos, viewport->width(), size);
        const QPoint at = viewport->mapTo(top, r.topLeft());
        const QPoint centre = viewport->mapTo(top, r.center());
        QString line =
                QStringLiteral("section %1 (%2 %3): \"%4\", centre (%5, %6), rect (%7, %8, %9x%10)")
                        .arg(visual)
                        .arg(kind)
                        .arg(logical)
                        .arg(header->model()
                                     ->headerData(logical, header->orientation(), Qt::DisplayRole)
                                     .toString())
                        .arg(centre.x())
                        .arg(centre.y())
                        .arg(at.x())
                        .arg(at.y())
                        .arg(r.width())
                        .arg(r.height());
        if (header->isSectionHidden(logical)) {
            line += QStringLiteral(", hidden");
        } else if (!r.intersects(viewport->rect())) {
            line += QStringLiteral(", scrolled out of sight");
        }
        if (header->isSortIndicatorShown() && header->sortIndicatorSection() == logical) {
            line += header->sortIndicatorOrder() == Qt::AscendingOrder
                    ? QStringLiteral(", sorted ascending")
                    : QStringLiteral(", sorted descending");
        }
        lines << line;
    }
    if (count > kMaxSectionsListed)
        lines << QStringLiteral("sections: %1 more not listed").arg(count - kMaxSectionsListed);
    if (!lines.isEmpty()) {
        lines.prepend(
                QStringLiteral("sections (in the order shown, window coordinates): %1").arg(count));
    }
    return lines;
}

/// @brief A QStatusBar's temporary message, which isn't a property, under its getter's name;
///        nothing for other objects.
QList<std::pair<QString, QString>> statusValues(const QObject *object)
{
    const auto *bar = qobject_cast<const QStatusBar *>(object);
    if (!bar)
        return { };
    return { { QStringLiteral("currentMessage"), bar->currentMessage() } };
}

/// @brief object_inspect's line for a QStatusBar: the message it shows now, if any.
QStringList statusLines(const QObject *object)
{
    QStringList lines;
    for (const auto &[name, message] : statusValues(object)) {
        if (!message.isEmpty())
            lines << QStringLiteral("%1: \"%2\"").arg(name, message);
    }
    return lines;
}

/// @brief What the `windows` source asks about @p object, a widget (design 0151).
WidgetFacts widgetFacts(const QObject *object)
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): asked only of widgets, and qobject_cast fails at the end of a destructor
    const auto *widget = static_cast<const QWidget *>(object);
    const QWidget *parent = widget->isWindow() ? nullptr : widget->parentWidget();
    return { widget->isWindow(),
             widget->isVisible(),
             !parent || parent->isVisible(),
             widget->testAttribute(Qt::WA_WState_ExplicitShowHide),
             widget->testAttribute(Qt::WA_DontShowOnScreen),
             widget->windowType() };
}

/// @brief The windows that are widgets.
QObjectList widgetWindows()
{
    QObjectList windows;
    for (QWidget *window : QApplication::topLevelWidgets())
        windows << window;
    return windows;
}

} // namespace

void installWidgetsIntegration()
{
    Gui::setWidgetHooks({ widgetFacts, widgetWindows });
    Gui::registerIntegration(std::make_unique<WidgetsIntegration>());
    ObjectTree::addInspectProvider(QStringLiteral("widgets"), [](const QObject *object) {
        return tabLines(object) + sectionLines(object) + statusLines(object);
    });
    Detail::setExtraValues(statusValues);
    static const bool once = [] {
        Graphics::install();
        ClickPoint::addResolver(checkableClickPoint);
        ShownText::addResolver(widgetText);
        ShownActions::addResolver(shownActions);
        return true;
    }();
    Q_UNUSED(once);
}

} // namespace Sonde
