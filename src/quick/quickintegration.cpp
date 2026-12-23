/// @file quickintegration.cpp
/// @brief GuiIntegration for Qt Quick.

#include <sonde/guiintegration.h>
#include <sonde/quickintegration.h>

#include <sonde/logeventsource.h>
#include <sonde/objecttree.h>

#include "eventstack_p.h"
#include "jsvalues_p.h"
#include "qmldebugclient_p.h"
#include "handoverpanel_p.h"
#include "quickintegration_p.h"
#include "qmltemplates_p.h"
#include "showntext_p.h"

#include <algorithm>
#include <optional>
#include <utility>

#include <QtCore/QAbstractItemModel>
#include <QtCore/QJsonArray>
#include <QtCore/QMetaMethod>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtQml/QJSValue>
#include <QtQml/qqml.h>
#include <QtQml/QQmlContext>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickRenderControl>
#include <QtQuick/QQuickWindow>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>

namespace Sonde {

namespace {

/// @brief @p parent's child items in paint order: by z, then in childItems() order.
///
/// childItems() alone is not paint order: a control's background has z -1 but is
/// often its last child, so it would look as if it were drawn over the content.
QList<QQuickItem *> paintOrder(const QQuickItem *parent)
{
    QList<QQuickItem *> kids = parent->childItems();
    std::stable_sort(kids.begin(), kids.end(),
                     [](const QQuickItem *a, const QQuickItem *b) { return a->z() < b->z(); });
    return kids;
}

QString releasedByView(const QObject *object);

/// Topmost visible item containing `scenePos`, depth first in paint order; @p skip, and what
/// is below it, are passed over.
QQuickItem *deepestItemAt(QQuickItem *item, const QPointF &scenePos,
                          const QQuickItem *skip = nullptr)
{
    // Sonde's hand-over panel isn't the application's (design 0048).
    if (item == skip || !item->isVisible() || item->opacity() <= 0
        || item->property("sondeHandoverPanel").toBool() || !releasedByView(item).isEmpty()) {
        return nullptr;
    }
    const auto kids = paintOrder(item);
    for (auto it = kids.crbegin(); it != kids.crend(); ++it) {
        if (QQuickItem *hit = deepestItemAt(*it, scenePos, skip))
            return hit;
    }
    const QPointF local = item->mapFromScene(scenePos);
    if (item->contains(local) && item->width() > 0 && item->height() > 0)
        return item;
    return nullptr;
}

/// @brief Whether a modal Qt Quick Controls popup is open in @p overlay, the window's
///        overlay: it then takes the input outside the popup. An open popup's item is in the
///        overlay, whatever the popup's QObject parent, or none.
bool modalPopupOpen(const QQuickItem *overlay)
{
    const QList<QQuickItem *> items = overlay->childItems();
    return std::any_of(items.cbegin(), items.cend(), [](const QQuickItem *item) {
        if (!item->isVisible())
            return false;
        for (const QObject *o = item; o; o = o->parent()) {
            if (o->inherits("QQuickPopup"))
                return o->property("modal").toBool();
        }
        return false;
    });
}

/// @brief Calls @p view's invokable @p name(@p arg) returning a QQuickItem*, converting @p arg
///        to the parameter type (an int for ListView, a QModelIndex for TableView).
QQuickItem *itemFrom(QObject *view, const char *name, const QVariant &arg)
{
    const QMetaObject *mo = view->metaObject();
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.name() != name || m.parameterCount() != 1)
            continue;
        QVariant converted = arg;
        if (!converted.convert(m.parameterMetaType(0)))
            continue;
        QQuickItem *item = nullptr;
        if (m.invoke(view, Qt::DirectConnection,
                     QGenericReturnArgument("QQuickItem*", static_cast<void *>(&item)),
                     QGenericArgument(m.parameterTypeName(0).constData(), converted.constData())))
            return item;
    }
    return nullptr;
}

/// @brief The attached object @p view's type gives @p item (`ListView.view` and the like),
///        if there is one: a ListView or GridView makes one for each delegate, and for its
///        header and footer too. None is created here.
const QObject *viewAttached(const QQuickItem *item, QObject *view)
{
    for (const QMetaObject *mo = view->metaObject(); mo; mo = mo->superClass()) {
        if (const QQmlAttachedPropertiesFunc func = qmlAttachedPropertiesFunction(view, mo)) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only read, none created
            return qmlAttachedPropertiesObject(const_cast<QQuickItem *>(item), func, false);
        }
    }
    return nullptr;
}

/// @brief Calls @p view's invokable @p name(@p x, @p y) returning a QQuickItem*.
QQuickItem *itemFrom(QObject *view, const char *name, qreal x, qreal y)
{
    QQuickItem *item = nullptr;
    QMetaObject::invokeMethod(view, name, Qt::DirectConnection, Q_RETURN_ARG(QQuickItem *, item),
                              Q_ARG(qreal, x), Q_ARG(qreal, y));
    return item;
}

/// @brief Where @p item is in its view's model: its model item's index (or row and column),
///        else the delegate's own required properties of those names. std::nullopt if
///        neither says.
std::optional<QVariant> placeInModel(const QQuickItem *item, bool table)
{
    // A delegate's own context has the delegate as its object, and the context it was
    // created in has its model item (a QQmlDelegateModelItem: a removed row's index is -1).
    // With required properties, Qt takes the model item out of the context.
    const QObject *source = nullptr;
    const QQmlContext *context = qmlContext(item);
    for (int level = 0; context && level < 2 && !source; ++level) {
        if (const QObject *o = context->contextObject(); o && o->inherits("QQmlDelegateModelItem"))
            source = o;
        context = context->parentContext();
    }
    if (!source)
        source = item;
    if (table) {
        const QVariant row = source->property("row");
        const QVariant column = source->property("column");
        if (!row.isValid() || !column.isValid())
            return std::nullopt;
        return QVariant(QPoint(column.toInt(), row.toInt()));
    }
    QVariant index = source->property("index");
    if (!index.isValid())
        return std::nullopt;
    return index;
}

/// @brief Whether @p item, a child of @p view's content item, is one of its delegates, not
///        the header, footer, highlight or a section delegate of a ListView or GridView.
bool isDelegateOf(const QQuickItem *item, QObject *view, bool table)
{
    for (const char *own : { "headerItem", "footerItem", "highlightItem" }) {
        if (view->property(own).value<QQuickItem *>() == item)
            return false;
    }
    // A section delegate is made in a context that names its section.
    const QQmlContext *context = table ? nullptr : qmlContext(item);
    for (int level = 0; context && level < 2; ++level, context = context->parentContext()) {
        if (context->contextProperty(QStringLiteral("section")).isValid())
            return false;
    }
    // Every delegate has the view's attached object, which a TableView makes only when the
    // delegate uses it.
    const QObject *attached = viewAttached(item, view);
    return attached ? attached->property("view").value<QObject *>() == view : table;
}

/// @brief The item @p view holds where @p item, one of its delegates, is: at its place in
///        the model, or, when nothing says where that is, at its centre in the content
///        item's coordinates. @p item itself when that can't be told: an item with no size
///        can't be told from a neighbour at its centre.
const QQuickItem *heldInPlaceOf(const QQuickItem *item, QObject *view, bool table)
{
    if (const std::optional<QVariant> place = placeInModel(item, table))
        return itemFrom(view, table ? "itemAtCell" : "itemAtIndex", *place);
    if (item->width() <= 0 || item->height() <= 0)
        return item;
    const QPointF centre = item->position() + QPointF(item->width(), item->height()) / 2;
    if (!table)
        return itemFrom(view, "itemAt", centre.x(), centre.y());
    QPoint cell;
    QMetaObject::invokeMethod(view, "cellAtPosition", Qt::DirectConnection,
                              Q_RETURN_ARG(QPoint, cell), Q_ARG(QPointF, centre),
                              Q_ARG(bool, false));
    return itemFrom(view, "itemAtCell", QVariant(cell));
}

/// @brief "released by its view" when @p object is a delegate a ListView, GridView or
///        TableView (or TreeView) no longer holds as one of its items: pooled for reuse, or
///        removed and still in its remove transition (design 0108). Qt culls such a delegate
///        but leaves it visible. Empty for anything else, including the view's own items,
///        its header, footer, highlight and section delegates.
QString releasedByView(const QObject *object)
{
    const auto *item = qobject_cast<const QQuickItem *>(object);
    const QQuickItem *content = item ? item->parentItem() : nullptr;
    QQuickItem *view = content ? content->parentItem() : nullptr;
    if (!view)
        return { };
    const bool table = view->inherits("QQuickTableView");
    if ((!table && !view->inherits("QQuickItemView"))
        || view->property("contentItem").value<QQuickItem *>() != content
        || !isDelegateOf(item, view, table)) {
        return { };
    }
    return heldInPlaceOf(item, view, table) == item ? QString()
                                                    : QStringLiteral("released by its view");
}

/// @brief @p item, or the ancestor of it, that its view released (releasedByView()): Qt
///        culls the whole delegate. nullptr if there is none.
const QQuickItem *releasedAncestor(const QQuickItem *item)
{
    for (const QQuickItem *at = item; at; at = at->parentItem()) {
        if (!releasedByView(at).isEmpty())
            return at;
    }
    return nullptr;
}

/// @brief QQuickItemView::Contain (ListView, GridView): a PositionMode value.
constexpr int kItemViewContain = 4;
/// @brief QQuickTableView::Contain: TableView's PositionModeFlag uses Qt::Alignment values
///        (4 would be AlignHCenter there, which only moves horizontally).
constexpr int kTableViewContain = 0x2000;

/// @brief Calls @p view's positionViewAtIndex(index, Contain) so the cell is visible.
void positionAt(QObject *view, const QVariant &index, bool table)
{
    const QMetaObject *mo = view->metaObject();
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.name() != "positionViewAtIndex" || m.parameterCount() != 2)
            continue;
        QVariant first = index;
        QVariant mode(table ? kTableViewContain : kItemViewContain);
        if (!first.convert(m.parameterMetaType(0)) || !mode.convert(m.parameterMetaType(1)))
            continue;
        if (m.invoke(view, Qt::DirectConnection,
                     QGenericArgument(m.parameterTypeName(0).constData(), first.constData()),
                     QGenericArgument(m.parameterTypeName(1).constData(), mode.constData())))
            return;
    }
}

/// @brief Where @p window's scene is drawn, if a render control draws it inside another
///        window, as a QQuickWidget's is (design 0065): that window, and the scene's origin
///        in it. Otherwise a null window.
std::pair<QWindow *, QPoint> drawnIn(QQuickWindow *window)
{
    QPoint offset;
    QWindow *real = QQuickRenderControl::renderWindowFor(window, &offset);
    return { real, offset };
}

/// @brief The global position of @p window's scene origin, where it is drawn.
QPoint sceneOrigin(QQuickWindow *window)
{
    const auto [real, offset] = drawnIn(window);
    return real ? real->mapToGlobal(offset) : window->mapToGlobal(QPoint(0, 0));
}

/// @brief The scene of @p widget, a QQuickWidget (design 0065): the hidden QQuickWindow drawn
///        into the widget's window where the widget is. Matched by place, or, for a widget
///        that isn't shown, by the QML engine it owns. Null for anything else.
QQuickWindow *sceneOf(QObject *widget)
{
    if (!widget || !widget->inherits("QQuickWidget"))
        return nullptr;
    // Sonde::Quick doesn't link Qt Widgets: the Widgets integration says where the widget is.
    const auto where = Gui::objectGeometry(widget);
    const auto *engine = widget->findChild<QQmlEngine *>(Qt::FindDirectChildrenOnly);
    QQuickWindow *byEngine = nullptr;
    const auto windows = QGuiApplication::allWindows();
    for (QWindow *w : windows) {
        auto *qw = qobject_cast<QQuickWindow *>(w);
        if (!qw)
            continue;
        const auto [real, offset] = drawnIn(qw);
        if (!real)
            continue;
        if (where && where->window == real && where->rect.topLeft().toPoint() == offset)
            return qw;
        const auto roots = qw->contentItem()->childItems();
        if (engine && std::any_of(roots.cbegin(), roots.cend(), [engine](const QQuickItem *i) {
                return qmlEngine(i) == engine;
            })) {
            byEngine = qw;
        }
    }
    return byEngine;
}

/// @brief {"x", "y", "width", "height"}.
QJsonObject rectJson(const QRectF &r)
{
    return { { QStringLiteral("x"), r.x() },
             { QStringLiteral("y"), r.y() },
             { QStringLiteral("width"), r.width() },
             { QStringLiteral("height"), r.height() } };
}

/// @brief The anchors set on @p item, by name (QQuickAnchors is private API, read as properties).
QJsonObject anchorsJson(const QQuickItem *item)
{
    QJsonObject out;
    const auto *anchors = item->property("anchors").value<QObject *>();
    if (!anchors)
        return out;
    for (const char *name : { "fill", "centerIn" }) {
        if (const auto *target = anchors->property(name).value<QObject *>())
            out.insert(QString::fromLatin1(name), ObjectTree::describeBrief(target));
    }
    for (const char *name :
         { "margins", "leftMargin", "rightMargin", "topMargin", "bottomMargin" }) {
        const double v = anchors->property(name).toDouble();
        if (v != 0)
            out.insert(QString::fromLatin1(name), v);
    }
    return out;
}

/// @brief The most items itemsAbove() lists.
constexpr qsizetype kMaxItemsAbove = 10;

/// @brief The rectangle of @p item in scene coordinates.
QRectF sceneRect(const QQuickItem *item)
{
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
}

/// @brief Items drawn over an item, without repeats, at most kMaxItemsAbove.
struct DrawnOver
{
    QRectF mine; ///< The item's rectangle in the scene.
    QStringList found; ///< The items, described, in the order found.

    /// @brief Adds @p item; @return whether there is room for more.
    bool add(const QQuickItem *item)
    {
        const QString described = ObjectTree::describe(item);
        if (!found.contains(described))
            found.append(described);
        return found.size() < kMaxItemsAbove;
    }
    /// @brief Adds the items in @p subtree that draw something over the item: visible, not
    ///        transparent, with contents of their own. A hidden or transparent item hides its
    ///        whole subtree. @return whether there is room for more.
    bool addSubtree(const QQuickItem *subtree)
    {
        if (!subtree->isVisible() || subtree->opacity() <= 0 || !releasedByView(subtree).isEmpty())
            return true;
        if (subtree->flags().testFlag(QQuickItem::ItemHasContents)
            && sceneRect(subtree).intersects(mine) && !add(subtree))
            return false;
        const auto kids = paintOrder(subtree);
        return std::all_of(kids.begin(), kids.end(),
                           [this](const QQuickItem *child) { return addSubtree(child); });
    }
};

/// @brief Visible items drawn over @p item that overlap it: its later siblings (in paint
///        order, by z), and anything drawn in the subtrees painted after it or after any of
///        its ancestors, such as a label in another delegate or map item (at most
///        kMaxItemsAbove).
QJsonArray itemsAbove(const QQuickItem *item)
{
    DrawnOver over{ sceneRect(item), { } };
    for (const QQuickItem *node = item; node->parentItem(); node = node->parentItem()) {
        bool after = false;
        for (const QQuickItem *s : paintOrder(node->parentItem())) {
            if (s == node) {
                after = true;
                continue;
            }
            if (!after || !s->isVisible() || s->opacity() <= 0 || !releasedByView(s).isEmpty())
                continue;
            // A later sibling of the item itself counts even with no contents of its own (an
            // empty MouseArea over a button takes its clicks); further out, only what draws.
            if (node == item && sceneRect(s).intersects(over.mine) && !over.add(s))
                return QJsonArray::fromStringList(over.found);
            if (!over.addSubtree(s))
                return QJsonArray::fromStringList(over.found);
        }
    }
    return QJsonArray::fromStringList(over.found);
}

/// @brief The nearest ancestor with clip set, and how much of @p item it cuts off.
QJsonObject clipJson(const QQuickItem *item)
{
    const QRectF mine = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    for (const QQuickItem *p = item->parentItem(); p; p = p->parentItem()) {
        if (!p->clip())
            continue;
        const QRectF bounds = p->mapRectToScene(QRectF(0, 0, p->width(), p->height()));
        const QRectF shown = mine.intersected(bounds);
        const double area = mine.width() * mine.height();
        const double visible = area > 0 ? shown.width() * shown.height() / area : 1.0;
        return { { QStringLiteral("clippedBy"), ObjectTree::describeBrief(p) },
                 { QStringLiteral("visibleFraction"), qRound(visible * 100) / 100.0 } };
    }
    return { };
}

/// @brief Notes that explain an item's size and visibility.
QJsonArray itemNotes(const QQuickItem *item, const QJsonObject &clip, const QJsonArray &above)
{
    QJsonArray notes;
    if (item->width() <= 0 || item->height() <= 0)
        notes.append(QStringLiteral("has no size: nothing is drawn and it can't be hit"));
    if (item->implicitWidth() > item->width() || item->implicitHeight() > item->height())
        notes.append(QStringLiteral("smaller than its implicit size: its contents may be cut off"));
    if (!item->isVisible()) {
        notes.append(item->property("visible").toBool()
                             ? QStringLiteral("not visible: a parent is hidden")
                             : QStringLiteral("hidden"));
    }
    if (const QQuickItem *released = releasedAncestor(item)) {
        notes.append(released == item
                             ? QStringLiteral("released by its view (pooled for reuse, or being "
                                              "removed): it isn't one of the view's rows now")
                             : QStringLiteral("in %1, which its view released (pooled for reuse, "
                                              "or being removed)")
                                       .arg(ObjectTree::describeBrief(released)));
    }
    if (item->opacity() <= 0)
        notes.append(QStringLiteral("fully transparent (opacity 0), but it still takes input"));
    if (clip.value(QStringLiteral("visibleFraction")).toDouble(1) < 1)
        notes.append(QStringLiteral("partly cut off by an ancestor with clip: true"));
    if (const QQuickItem *parent = item->parentItem()) {
        const QRectF inParent(item->position(), item->size());
        if (!QRectF(0, 0, parent->width(), parent->height()).contains(inParent))
            notes.append(QStringLiteral("extends outside its parent"));
    }
    if (!above.isEmpty())
        notes.append(QStringLiteral("overlapped by items stacked above it (see itemsAbove)"));
    return notes;
}

/// @brief How far a Control's background may extend past the control: its negative insets.
QMarginsF backgroundAllowance(const QQuickItem *item)
{
    const QQuickItem *control = item->parentItem();
    if (!control || control->property("background").value<QQuickItem *>() != item)
        return { };
    const auto negative = [control](const char *name) {
        return qMax(0.0, -control->property(name).toDouble());
    };
    return { negative("leftInset"), negative("topInset"), negative("rightInset"),
             negative("bottomInset") };
}

/// @brief Negative anchor margins on @p item, e.g. "anchors.bottomMargin: -12".
QStringList anchorCauses(const QQuickItem *item)
{
    QStringList causes;
    const auto *anchors = item->property("anchors").value<QObject *>();
    if (!anchors)
        return causes;
    for (const char *name : { "leftMargin", "topMargin", "rightMargin", "bottomMargin" }) {
        const double v = anchors->property(name).toDouble();
        if (v < 0)
            causes << QStringLiteral("anchors.%1: %2").arg(QLatin1StringView(name)).arg(v);
    }
    return causes;
}

/// @brief Whether @p item looks like a decoration: no children, no text, no input.
bool looksLikeDecoration(const QQuickItem *item)
{
    return item->childItems().isEmpty() && item->metaObject()->indexOfProperty("text") < 0
            && item->acceptedMouseButtons() == Qt::NoButton && !item->acceptHoverEvents()
            && !item->acceptTouchEvents();
}

/// @brief @p item's rectangle in global coordinates.
QRectF globalRect(const QQuickItem *item)
{
    const QRectF scene = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    return scene.translated(sceneOrigin(item->window()));
}

/// @brief Whether @p item is @p root or below it (@p root may be a window or an item).
bool isAtOrBelow(const QQuickItem *item, const QObject *root)
{
    if (const auto *window = qobject_cast<const QQuickWindow *>(root))
        return item->window() == window;
    for (const QQuickItem *i = item; i; i = i->parentItem()) {
        if (i == root)
            return true;
    }
    return false;
}

/// @brief The open Qt Quick Controls popups whose parent item is @p root or below it.
QList<OpenPopup> quickPopups(QObject *root)
{
    const auto *window = qobject_cast<const QQuickWindow *>(root);
    if (const auto *item = qobject_cast<QQuickItem *>(root))
        window = item->window();
    if (!window)
        return { };
    // A popup's QObject parent is where it was declared: below the window or its content item.
    QList<QObject *> candidates = window->findChildren<QObject *>();
    candidates << window->contentItem()->findChildren<QObject *>();
    QSet<QObject *> seen;
    QList<OpenPopup> popups;
    for (QObject *o : std::as_const(candidates)) {
        if (seen.contains(o) || !o->inherits("QQuickPopup") || !o->property("visible").toBool())
            continue;
        seen.insert(o);
        auto *opener = o->property("parent").value<QQuickItem *>();
        // The popup's own item is the parent of its content item.
        const auto *content = o->property("contentItem").value<QQuickItem *>();
        const QQuickItem *popupItem = content ? content->parentItem() : nullptr;
        if (!opener || !popupItem || !popupItem->window() || !isAtOrBelow(opener, root))
            continue;
        OpenPopup p;
        p.popup = o;
        p.opener = opener;
        p.rect = globalRect(popupItem);
        if (popupItem->window() == opener->window()) {
            QQuickWindow *w = opener->window();
            p.bounds = QRectF(sceneOrigin(w), QSizeF(w->size()));
            // In a QQuickWidget, the scene is the widget (design 0065).
            p.boundsName = drawnIn(w).first ? QStringLiteral("the QQuickWidget")
                                            : QStringLiteral("the window");
        } else if (const QScreen *screen = popupItem->window()->screen()) {
            p.bounds = screen->availableGeometry();
            p.boundsName = QStringLiteral("the screen");
            p.window = popupItem->window();
        } else {
            continue;
        }
        popups << p;
    }
    return popups;
}

/// @brief Adds the Flickables (ListView, ScrollView, ...) at or below @p item that are moving.
void collectMovingFlickables(QQuickItem *item, QObjectList *out)
{
    if (!item->isVisible())
        return;
    if (item->inherits("QQuickFlickable") && item->property("moving").toBool())
        out->append(item);
    const auto children = item->childItems();
    for (QQuickItem *child : children)
        collectMovingFlickables(child, out);
}

/// @brief GuiIntegration for QQuickWindow and QQuickItem.
class QuickIntegration : public GuiIntegration
{
public:
    QString name() const override { return QStringLiteral("quick"); }

    Expected<QImage> grabWindow(QWindow *window) override
    {
        auto *qw = qobject_cast<QQuickWindow *>(window);
        if (!qw)
            return notHandled();
        QImage image = qw->grabWindow();
        if (image.isNull())
            return failure(QStringLiteral("the scene graph didn't render it"));
        return image;
    }

    Expected<ScreenRect> objectGeometry(QObject *object) override
    {
        const auto *item = qobject_cast<QQuickItem *>(object);
        if (!item)
            return notHandled();
        if (!item->window()) {
            return failure(
                    QStringLiteral("%1 is not in a window").arg(ObjectTree::describeBrief(item)));
        }
        if (!item->isVisible())
            return failure(QStringLiteral("%1 is hidden").arg(ObjectTree::describeBrief(item)));
        // A delegate its view let go is still visible, but culled (design 0108).
        if (const QQuickItem *released = releasedAncestor(item)) {
            return failure(QStringLiteral("%1 was released by its view (pooled for reuse, or "
                                          "being removed): it isn't one of the view's rows now")
                                   .arg(ObjectTree::describeBrief(released)));
        }
        const QRectF scene = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        // A QQuickWidget's scene is drawn in the widget's window (design 0065): there, a
        // user sees it, and input reaches it through the widget.
        if (const auto [real, offset] = drawnIn(item->window()); real)
            return ScreenRect{ real, scene.translated(offset) };
        return ScreenRect{ item->window(), scene };
    }

    Expected<ScreenRect> embeddedWindow(QObject *object) override
    {
        QQuickWindow *scene = sceneOf(object);
        if (!scene)
            return notHandled();
        return ScreenRect{ scene, QRectF(drawnIn(scene).second, QSizeF(scene->size())) };
    }

    Expected<FocusStep> focusBelow(QObject *focus) override
    {
        // A QQuickWidget holds the window's focus; its scene's focus item has it really.
        const QQuickWindow *scene = sceneOf(focus);
        if (!scene || !scene->activeFocusItem())
            return notHandled();
        return FocusStep{ scene->activeFocusItem(), QStringLiteral("the scene's focus item") };
    }

    Expected<QObjectList> children(QObject *object) override
    {
        // A QQuickWidget's items, then its own children (design 0065).
        if (const QQuickWindow *scene = sceneOf(object)) {
            QObjectList list;
            const auto roots = scene->contentItem()->childItems();
            for (QQuickItem *root : roots)
                list << root;
            list << object->children();
            return list;
        }
        if (const auto *qw = qobject_cast<QQuickWindow *>(object)) {
            QObjectList list{ qw->contentItem() };
            return list;
        }
        if (const auto *item = qobject_cast<QQuickItem *>(object)) {
            QObjectList list;
            const auto kids = item->childItems();
            for (QQuickItem *k : kids)
                list << k;
            return list;
        }
        return notHandled();
    }

    Expected<QObject *> createHandoverPanel(QWindow *window, QObject *state) override
    {
        auto *qw = qobject_cast<QQuickWindow *>(window);
        if (!qw)
            return notHandled();
        return createHandoverPanelItem(qw, state);
    }

    Expected<QObjectList> hoverAt(QWindow *window, const QPointF &pos) override
    {
        const auto *qw = qobject_cast<const QQuickWindow *>(window);
        if (!qw)
            return notHandled();
        // The deepest item under the point and the items it is in: those that accept hover
        // events, or have a HoverHandler (design 0053).
        QObjectList out;
        for (QQuickItem *item = deepestItemAt(qw->contentItem(), pos); item;
             item = item->parentItem()) {
            const QObjectList kids = item->children();
            const bool handler = std::any_of(kids.cbegin(), kids.cend(), [](const QObject *k) {
                return k->inherits("QQuickHoverHandler");
            });
            if (item->acceptHoverEvents() || handler)
                out << item;
        }
        return out;
    }

    Expected<QObject *> objectAt(QWindow *window, const QPointF &pos) override
    {
        auto *qw = qobject_cast<QQuickWindow *>(window);
        if (!qw)
            return notHandled();
        QQuickItem *hit = deepestItemAt(qw->contentItem(), pos);
        // Qt Quick Controls' overlay covers the window while a popup (a toast, say) is open.
        // Where no popup is, it takes no input unless a modal popup is open, and a click
        // there goes to what is below it: so does object_at.
        if (hit && hit->inherits("QQuickOverlay") && !modalPopupOpen(hit))
            hit = deepestItemAt(qw->contentItem(), pos, hit);
        return hit ? static_cast<QObject *>(hit) : qw;
    }

    Expected<QAbstractItemModel *> model(QObject *object) override
    {
        if (!qobject_cast<QQuickItem *>(object))
            return notHandled();
        return qobject_cast<QAbstractItemModel *>(object->property("model").value<QObject *>());
    }

    Expected<bool> isExpanded(QObject *view, const QModelIndex &index) override
    {
        // TreeView's methods are Q_INVOKABLE, so its private header isn't needed.
        if (!view->inherits("QQuickTreeView"))
            return notHandled();
        int row = -1;
        if (!QMetaObject::invokeMethod(view, "rowAtIndex", Q_RETURN_ARG(int, row),
                                       Q_ARG(QModelIndex, index))) {
            return failure(QStringLiteral("%1 can't say which row a cell is in")
                                   .arg(ObjectTree::describeBrief(view)));
        }
        if (row < 0)
            return false; // not shown: below a collapsed row
        bool expanded = false;
        QMetaObject::invokeMethod(view, "isExpanded", Q_RETURN_ARG(bool, expanded),
                                  Q_ARG(int, row));
        return expanded;
    }

    Expected<ScreenRect> cellGeometry(QObject *view, const QModelIndex &index,
                                      ScrollToCell scroll) override
    {
        if (!qobject_cast<QQuickItem *>(view))
            return notHandled();
        if (model(view).value_or(nullptr) != index.model()) {
            return failure(QStringLiteral("The cell isn't in the model %1 shows")
                                   .arg(ObjectTree::describeBrief(view)));
        }
        // TableView takes a QModelIndex; ListView and GridView take a row.
        const bool table = view->inherits("QQuickTableView");
        const QVariant arg = table ? QVariant::fromValue(index) : QVariant(index.row());
        // A view whose model just changed has not laid it out yet: there are no delegates
        // to find, and nothing to scroll. Finish that layout first (ListView, GridView and
        // TableView all have forceLayout()).
        QMetaObject::invokeMethod(view, "forceLayout");
        if (scroll == ScrollToCell::Yes) {
            positionAt(view, arg, table);
            // TableView applies the new position at its next polish; lay out now so the
            // delegate exists (ListView, GridView and TableView all have forceLayout()).
            QMetaObject::invokeMethod(view, "forceLayout");
        }
        QQuickItem *item = itemFrom(view, "itemAtIndex", arg);
        if (!item) {
            return failure(QStringLiteral("%1 has no delegate for the cell (scrolled away, or "
                                          "filtered out)")
                                   .arg(ObjectTree::describeBrief(view)));
        }
        return objectGeometry(item);
    }

    Expected<QJsonObject> layoutInfo(QObject *object) override
    {
        const auto *item = qobject_cast<QQuickItem *>(object);
        if (!item)
            return notHandled();
        const QJsonObject clip = clipJson(item);
        const QJsonArray above = itemsAbove(item);
        QJsonObject info{
            { QStringLiteral("geometry"), rectJson(QRectF(item->position(), item->size())) },
            { QStringLiteral("sceneGeometry"),
              rectJson(item->mapRectToScene(QRectF(0, 0, item->width(), item->height()))) },
            { QStringLiteral("implicitSize"),
              QJsonObject{ { QStringLiteral("width"), item->implicitWidth() },
                           { QStringLiteral("height"), item->implicitHeight() } } },
            { QStringLiteral("z"), item->z() },
            { QStringLiteral("opacity"), item->opacity() },
            { QStringLiteral("clip"), item->clip() },
            { QStringLiteral("itemsAbove"), above },
            { QStringLiteral("notes"), itemNotes(item, clip, above) },
        };
        if (const QJsonObject anchors = anchorsJson(item); !anchors.isEmpty())
            info.insert(QStringLiteral("anchors"), anchors);
        if (!clip.isEmpty())
            info.insert(QStringLiteral("clipping"), clip);
        return info;
    }

    Expected<OverflowFacts> overflowFacts(QObject *object) override
    {
        const auto *item = qobject_cast<QQuickItem *>(object);
        if (!item)
            return notHandled();
        OverflowFacts facts;
        facts.clips = item->clip();
        if (item->inherits("QQuickFlickable"))
            facts.scrolledContent = item->property("contentItem").value<QQuickItem *>();
        facts.allowed = backgroundAllowance(item);
        facts.causes = anchorCauses(item);
        facts.decoration = looksLikeDecoration(item);
        return facts;
    }

    QList<OpenPopup> openPopups(QObject *root) override { return quickPopups(root); }

    QObjectList movingViews(QWindow *window) override
    {
        QObjectList moving;
        if (const auto *qw = qobject_cast<const QQuickWindow *>(window))
            collectMovingFlickables(qw->contentItem(), &moving);
        return moving;
    }

    QJsonObject appInfo() override
    {
        // Whether qml_binding can see the bindings of properties declared in QML, and
        // where ui_open's template libraries and trust file are (design 0023).
        const QmlTemplates::Locations where = QmlTemplates::locate();
        return { { QStringLiteral("qmlBindingInspection"), QmlDebug::status() },
                 { QStringLiteral("qmlLibraries"),
                   QJsonObject{ { QStringLiteral("project"), where.project },
                                { QStringLiteral("projectFoundBy"), where.projectFoundBy },
                                { QStringLiteral("user"), where.user },
                                { QStringLiteral("trustFile"), where.trustFile } } } };
    }
};

/// @brief object_inspect's extra line for objects declared in QML: their file and id.
QStringList qmlSourceLines(const QObject *object)
{
    const QQmlContext *context = qmlContext(object);
    if (!context)
        return { };
    QString line = QStringLiteral("qml: ") + context->baseUrl().toString();
    const QString id = context->nameForObject(object);
    if (!id.isEmpty())
        line += QStringLiteral(", id: ") + id;
    return { line };
}

/// @brief Where a Text, TextEdit or TextInput (and the Controls built on them, Label,
///        TextField, TextArea) draws its text, in scene coordinates: its bounding rectangle,
///        which follows the text's alignment, cut to the item if it clips. None if it is
///        empty, hidden or transparent.
std::optional<QRectF> quickText(QObject *object)
{
    const auto *item = qobject_cast<const QQuickItem *>(object);
    if (!item || !item->isVisible()
        || !(item->inherits("QQuickText") || item->inherits("QQuickTextEdit")
             || item->inherits("QQuickTextInput"))
        || item->property("text").toString().isEmpty()) {
        return std::nullopt;
    }
    for (const QQuickItem *i = item; i; i = i->parentItem()) {
        if (i->opacity() <= 0)
            return std::nullopt;
    }
    QRectF r = item->boundingRect();
    if (item->clip())
        r &= QRectF(0, 0, item->width(), item->height());
    return item->mapRectToScene(r);
}

/// @brief What a QJSValue in @p v holds, for variantToJson() (design 0042): its
///        array, object, number or string; std::nullopt for any other value.
std::optional<QVariant> unwrapJsValue(const QVariant &v)
{
    if (v.metaType() != QMetaType::fromType<QJSValue>())
        return std::nullopt;
    const auto js = v.value<QJSValue>();
    if (js.isCallable())
        return QVariant(QStringLiteral("<function>"));
    QVariant plain = js.toVariant();
    if (plain.metaType() == QMetaType::fromType<QJSValue>())
        return QVariant(); // nothing plainer to show
    return plain;
}

/// @brief The QML engines Sonde can find that live on this thread, @p object's first.
QList<QQmlEngine *> enginesFor(const QObject *object)
{
    QList<QQmlEngine *> engines;
    const auto add = [&engines](QQmlEngine *engine) {
        if (engine && engine->thread() == QThread::currentThread() && !engines.contains(engine))
            engines.append(engine);
    };
    if (object && object->thread() == QThread::currentThread())
        add(qmlEngine(object));
    const QCoreApplication *app = QCoreApplication::instance();
    if (!app || app->thread() != QThread::currentThread())
        return engines;
    const auto windows = QGuiApplication::allWindows();
    for (QWindow *w : windows) {
        const auto *window = qobject_cast<QQuickWindow *>(w);
        if (!window)
            continue;
        add(qmlEngine(window));
        const auto items = window->contentItem()->childItems();
        for (const QQuickItem *item : items)
            add(qmlEngine(item));
    }
    // Looks at every object below the application: only when nothing else gave an engine.
    if (engines.isEmpty()) {
        const auto owned = app->findChildren<QQmlEngine *>();
        for (QQmlEngine *engine : owned)
            add(engine);
    }
    return engines;
}

/// @brief The QML functions running on this thread, top first (design 0150): from the `stack`
///        of an Error made there, whose lines are "function@file:line".
QJsonArray runningQml(const QObject *object)
{
    const auto engines = enginesFor(object);
    for (QQmlEngine *engine : engines) {
        // With an exception on its way, evaluating anything would swallow it: the
        // application's catch would never run.
        if (engine->hasError())
            continue;
        QJsonArray frames;
        const QStringList lines = engine->evaluate(QStringLiteral("new Error().stack"))
                                          .toString()
                                          .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            const qsizetype at = line.indexOf(QLatin1Char('@'));
            const qsizetype colon = line.lastIndexOf(QLatin1Char(':'));
            if (at < 0 || colon < at || line.startsWith(QLatin1Char('%')))
                continue; // "%entry" is the evaluation itself
            QString name = line.left(at);
            if (name.isEmpty()) {
                name = QStringLiteral("an anonymous function");
            } else if (!name.contains(QLatin1Char(' '))) {
                name += QStringLiteral("()"); // not "expression for onClicked"
            }
            frames.append(QJsonObject{ { QStringLiteral("name"), name },
                                       { QStringLiteral("file"), line.mid(at + 1, colon - at - 1) },
                                       { QStringLiteral("line"), line.mid(colon + 1).toInt() },
                                       { QStringLiteral("qml"), true } });
        }
        if (!frames.isEmpty())
            return frames;
    }
    return { };
}

/// @brief Where QtQml is loaded: by a function of its own, as its data may be copied into the
///        program's.
Detail::ModuleRange qtQml()
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): a function's address
    return Detail::moduleRange(
            reinterpret_cast<quintptr>(QQmlEngine::staticMetaObject.d.static_metacall));
}

} // namespace

void installQuickGuiIntegration()
{
    Gui::registerIntegration(std::make_unique<QuickIntegration>());
    ObjectTree::addInspectProvider(QStringLiteral("quick"), qmlSourceLines);
    ObjectTree::addHiddenProvider(QStringLiteral("quick"), releasedByView);
    static const bool once = [] {
        ShownText::addResolver(quickText);
        Detail::setScriptStacks({ runningQml, qtQml() });
        return true;
    }();
    Q_UNUSED(once);
    JsValues::setUnwrapper(unwrapJsValue);
    JsValues::setEngineCheck([](const QObject *o) { return qjsEngine(o) != nullptr; });
}

bool qmlEngineExists()
{
    const QCoreApplication *app = QCoreApplication::instance();
    if (app && app->findChild<QQmlEngine *>())
        return true;
    const auto windows = QGuiApplication::allWindows();
    for (QWindow *w : windows) {
        const auto *qw = qobject_cast<QQuickWindow *>(w);
        if (!qw)
            continue;
        if (qmlEngine(qw))
            return true;
        const auto items = qw->contentItem()->childItems();
        for (const QQuickItem *item : items) {
            if (qmlEngine(item))
                return true;
        }
    }
    return false;
}

void installQuickIntegration()
{
    // Design 0031 (R9): a late first call can't turn QML debugging on for the engine that
    // exists, and nothing else would say why qml_binding misses QML properties. Later calls
    // are fine: debugging started with the first.
    static bool called = false;
    if (!std::exchange(called, true)) {
        if (!QCoreApplication::instance()) {
            qCritical("Sonde: installQuickIntegration() was called before the application "
                      "object was created, so QML debugging can't be turned on, and qml_binding "
                      "will see only C++ properties. Call it right after creating the "
                      "QGuiApplication or QApplication.");
        } else if (qmlEngineExists()) {
            qCritical("Sonde: installQuickIntegration() was called after a QML engine was "
                      "created, so QML debugging can't be turned on for that engine, and "
                      "qml_binding will see only its C++ properties. Call it right after "
                      "creating the application object, before the first QQmlEngine or "
                      "QQmlApplicationEngine.");
        }
    }
    installQuickGuiIntegration();
    // Design 0022: QML debugging with only the engine debug service, so
    // qml_binding can see which QML properties are bound. Before any QML engine.
    QmlDebug::start();
    // Bindings broken by assignments, with where they were declared and broken:
    // as events, without changing the application's own log output.
    LogEventSource::captureCategory("qt.qml.binding.removal", QtInfoMsg);
}

} // namespace Sonde
