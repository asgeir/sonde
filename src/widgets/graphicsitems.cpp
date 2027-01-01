/// @file graphicsitems.cpp
/// @brief Graphics View items in the tree: QGraphicsObjects as they are, other items as
///        stand-ins (design 0052). Uses RTTI only where the application has it.

#include "graphicsitems_p.h"
#include "eventfilters_p.h"

#include "focuseventsource_p.h"
#include "standin_p.h"

#include <sonde/objecttree.h>
#include <sonde/standin.h>
#include <sonde/widgetsintegration.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QVariantMap>
#include <QtWidgets/QGraphicsItem>
#include <QtWidgets/QGraphicsObject>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsView>

#include <algorithm>
#include <array>
#include <utility>

#if defined(__cpp_rtti) || defined(__GXX_RTTI) || defined(_CPPRTTI)
#  define SONDE_HAVE_RTTI 1
#  include <typeinfo>
#  if defined(__GNUG__) || defined(__clang__)
#    include <cxxabi.h>
#    include <cstdlib>
#  endif
#endif

namespace Sonde {

namespace {

/// @brief Class names the application gave its item types (nameGraphicsItemType()).
QHash<int, QString> &namedTypes()
{
    static QHash<int, QString> names;
    return names;
}

/// @brief The Qt item class @p type names, or an empty string for QGraphicsItem itself or a
///        type of the application's.
QString qtClassOf(int type)
{
    switch (type) {
    case QGraphicsPathItem::Type:
        return QStringLiteral("QGraphicsPathItem");
    case QGraphicsRectItem::Type:
        return QStringLiteral("QGraphicsRectItem");
    case QGraphicsEllipseItem::Type:
        return QStringLiteral("QGraphicsEllipseItem");
    case QGraphicsPolygonItem::Type:
        return QStringLiteral("QGraphicsPolygonItem");
    case QGraphicsLineItem::Type:
        return QStringLiteral("QGraphicsLineItem");
    case QGraphicsPixmapItem::Type:
        return QStringLiteral("QGraphicsPixmapItem");
    case QGraphicsTextItem::Type:
        return QStringLiteral("QGraphicsTextItem");
    case QGraphicsSimpleTextItem::Type:
        return QStringLiteral("QGraphicsSimpleTextItem");
    case QGraphicsItemGroup::Type:
        return QStringLiteral("QGraphicsItemGroup");
    default:
        return { };
    }
}

/// @brief @p item's C++ class from RTTI, where the application has RTTI; empty otherwise.
QString rttiClassOf(const QGraphicsItem *item)
{
#ifdef SONDE_HAVE_RTTI
    const char *mangled = typeid(*item).name();
#  if defined(__GNUG__) || defined(__clang__)
    int status = 0;
    char *demangled = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    const QString name = status == 0 && demangled ? QString::fromLatin1(demangled)
                                                  : QString::fromLatin1(mangled);
    std::free(demangled); // NOLINT(cppcoreguidelines-no-malloc): __cxa_demangle's buffer
    return name;
#  else
    // MSVC: "class Foo" or "struct Foo".
    return QString::fromLatin1(mangled).section(u' ', -1);
#  endif
#else
    Q_UNUSED(item);
    return { };
#endif
}

/// @brief The class a stand-in shows for @p item, and its bases: the name the application
///        registered for its type(), else its class from RTTI, else the Qt class its type()
///        names, else QGraphicsItem (design 0052, decision 4).
std::pair<QString, QStringList> classOf(const QGraphicsItem *item)
{
    const int type = item->type();
    const QString qt = qtClassOf(type);
    QStringList bases;
    if (!qt.isEmpty())
        bases << qt;
    bases << QStringLiteral("QGraphicsItem");
    QString name = namedTypes().value(type);
    if (name.isEmpty())
        name = rttiClassOf(item);
    if (name.isEmpty() || name == QLatin1StringView("QGraphicsItem"))
        name = bases.takeFirst();
    bases.removeAll(name);
    return { name, bases };
}

/// @brief The names of @p flags that are set.
QStringList flagNames(QGraphicsItem::GraphicsItemFlags flags)
{
    static const std::array<std::pair<QGraphicsItem::GraphicsItemFlag, const char *>, 8> names{ {
            { QGraphicsItem::ItemIsMovable, "ItemIsMovable" },
            { QGraphicsItem::ItemIsSelectable, "ItemIsSelectable" },
            { QGraphicsItem::ItemIsFocusable, "ItemIsFocusable" },
            { QGraphicsItem::ItemClipsToShape, "ItemClipsToShape" },
            { QGraphicsItem::ItemClipsChildrenToShape, "ItemClipsChildrenToShape" },
            { QGraphicsItem::ItemIgnoresTransformations, "ItemIgnoresTransformations" },
            { QGraphicsItem::ItemIgnoresParentOpacity, "ItemIgnoresParentOpacity" },
            { QGraphicsItem::ItemStacksBehindParent, "ItemStacksBehindParent" },
    } };
    QStringList set;
    for (const auto &[flag, name] : names) {
        if (flags.testFlag(flag))
            set << QLatin1StringView(name);
    }
    return set;
}

/// @brief Most `data()` keys read, from 0.
constexpr int kDataKeys = 32;

/// @brief What the stand-in of @p item shows. @p item is in the scene when it is called.
QVariantMap itemProperties(const QGraphicsItem *item)
{
    QVariantMap p{
        { QStringLiteral("pos"), item->pos() },
        { QStringLiteral("scenePos"), item->scenePos() },
        { QStringLiteral("zValue"), item->zValue() },
        { QStringLiteral("visible"), item->isVisible() },
        { QStringLiteral("enabled"), item->isEnabled() },
        { QStringLiteral("opacity"), item->opacity() },
        { QStringLiteral("selected"), item->isSelected() },
        { QStringLiteral("hasFocus"), item->hasFocus() },
        { QStringLiteral("flags"), flagNames(item->flags()) },
        { QStringLiteral("toolTip"), item->toolTip() },
        { QStringLiteral("boundingRect"), item->boundingRect() },
        { QStringLiteral("sceneBoundingRect"), item->sceneBoundingRect() },
        { QStringLiteral("type"), item->type() },
    };
    QVariantMap data;
    for (int key = 0; key < kDataKeys; ++key) {
        if (const QVariant v = item->data(key); v.isValid())
            data.insert(QString::number(key), v);
    }
    if (!data.isEmpty())
        p.insert(QStringLiteral("data"), data);
    // Text items' text: type() says which, so no RTTI is needed.
    if (item->type() == QGraphicsTextItem::Type) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type() was checked
        p.insert(QStringLiteral("text"),
                 static_cast<const QGraphicsTextItem *>(item)->toPlainText());
    } else if (item->type() == QGraphicsSimpleTextItem::Type) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type() was checked
        p.insert(QStringLiteral("text"),
                 static_cast<const QGraphicsSimpleTextItem *>(item)->text());
    }
    return p;
}

/// @brief A point from what object_set gives: {"x": .., "y": ..} or [x, y].
std::optional<QPointF> pointFrom(const QVariant &v)
{
    const QVariantMap m = v.toMap();
    if (m.contains(QStringLiteral("x")) && m.contains(QStringLiteral("y"))) {
        return QPointF(m.value(QStringLiteral("x")).toDouble(),
                       m.value(QStringLiteral("y")).toDouble());
    }
    const QVariantList l = v.toList();
    if (l.size() == 2)
        return QPointF(l.at(0).toDouble(), l.at(1).toDouble());
    if (v.canConvert<QPointF>())
        return v.toPointF();
    return std::nullopt;
}

/// @brief The items of each scene that is asked about, by address: built once, and kept
///        while Detail::applicationTick() stays the same, that is, until the application's
///        code may have run (an event, or a tool calling into it), which alone can delete an
///        item. So a walk of thousands of items checks each in constant time, and never
///        against a stale list.
QHash<const QGraphicsScene *, QSet<quintptr>> &liveItems()
{
    static QHash<const QGraphicsScene *, QSet<quintptr>> live;
    return live;
}

/// @brief Whether an item at address @p key is in @p scene now.
bool isLive(const QGraphicsScene *scene, quintptr key)
{
    static quint64 builtAt = 0;
    auto &live = liveItems();
    if (const quint64 now = Detail::applicationTick(); now != builtAt) {
        live.clear();
        builtAt = now;
    }
    auto it = live.find(scene);
    if (it == live.end()) {
        QSet<quintptr> keys;
        for (const QGraphicsItem *item : scene->items())
            keys.insert(reinterpret_cast<quintptr>(item));
        it = live.insert(scene, keys);
    }
    return it->contains(key);
}

/// @brief Whether @p item is still in @p view's scene.
bool stillIn(const QGraphicsView *view, const QGraphicsItem *item)
{
    return view && view->scene() && isLive(view->scene(), reinterpret_cast<quintptr>(item));
}

/// @brief Writes property @p name of @p item, if it is one of those that may be written.
bool writeItem(QGraphicsItem *item, const QString &name, const QVariant &value)
{
    if (name == QLatin1StringView("pos")) {
        if (const auto p = pointFrom(value)) {
            item->setPos(*p);
            return true;
        }
        return false;
    }
    if (name == QLatin1StringView("zValue")) {
        item->setZValue(value.toDouble());
    } else if (name == QLatin1StringView("visible")) {
        item->setVisible(value.toBool());
    } else if (name == QLatin1StringView("enabled")) {
        item->setEnabled(value.toBool());
    } else if (name == QLatin1StringView("opacity")) {
        item->setOpacity(value.toDouble());
    } else if (name == QLatin1StringView("selected")) {
        item->setSelected(value.toBool());
    } else if (name == QLatin1StringView("toolTip")) {
        item->setToolTip(value.toString());
    } else {
        return false;
    }
    return true;
}

/// @brief The stand-in facts of @p item, shown in @p view.
StandInFacts factsFor(QGraphicsView *view, QGraphicsItem *item)
{
    StandInFacts facts;
    std::tie(facts.className, facts.bases) = classOf(item);
    const QPointer<QGraphicsView> guard(view);
    facts.properties = [guard, item] {
        return stillIn(guard, item) ? itemProperties(item) : QVariantMap();
    };
    facts.setProperty = [guard, item](const QString &name, const QVariant &value) {
        return stillIn(guard, item) && writeItem(item, name, value);
    };
    return facts;
}

/// @brief The object for each of @p items, below @p view.
QObjectList objectsFor(QGraphicsView *view, const QList<QGraphicsItem *> &items)
{
    QObjectList out;
    for (QGraphicsItem *item : items)
        out << Graphics::objectFor(view, item);
    return out;
}

/// @brief The view that shows @p item's scene first, the one the tree puts it under.
QGraphicsView *firstView(const QGraphicsItem *item)
{
    const QGraphicsScene *scene = item->scene();
    return scene && !scene->views().isEmpty() ? scene->views().first() : nullptr;
}

/// @brief The view @p object stands below, through its owners.
QGraphicsView *viewAbove(QObject *object)
{
    for (QObject *o = object; o; o = ObjectTree::standInParent(o)) {
        if (auto *view = qobject_cast<QGraphicsView *>(o))
            return view;
        if (const auto *go = qobject_cast<QGraphicsObject *>(o))
            return firstView(go);
    }
    return nullptr;
}

/// @brief The children the tree shows for @p object, if it is a view, an item or a stand-in
///        for one.
std::optional<QObjectList> graphicsChildren(QObject *object)
{
    if (auto *view = qobject_cast<QGraphicsView *>(object)) {
        QObjectList kids = view->children();
        const QGraphicsScene *scene = view->scene();
        if (!scene || scene->views().value(0) != view)
            return kids; // a scene shown by several views appears under the first
        QList<QGraphicsItem *> top;
        for (QGraphicsItem *item : scene->items(Qt::AscendingOrder)) {
            if (!item->parentItem())
                top << item;
        }
        return kids + objectsFor(view, top);
    }
    const auto in = Graphics::itemOf(object);
    if (!in)
        return std::nullopt;
    QObjectList kids;
    if (QGraphicsObject *go = in->item->toGraphicsObject()) {
        kids = go->children();
        if (const auto *proxy = qobject_cast<QGraphicsProxyWidget *>(go);
            proxy && proxy->widget()) {
            kids.removeAll(proxy->widget());
            kids.prepend(proxy->widget());
        }
    }
    const QObjectList items = objectsFor(in->view, in->item->childItems());
    for (QObject *o : items) {
        if (!kids.contains(o))
            kids << o;
    }
    return kids;
}

} // namespace

void nameGraphicsItemType(int type, const QString &className)
{
    namedTypes().insert(type, className);
}

namespace Graphics {

namespace {

/// @brief Connects to each Graphics View scene the first time it gets an event, so a change of
///        its focus item, which Qt's focus signals don't show, reaches the `focus` source
///        (design 0053).
class SceneWatcher : public QObject
{
public:
    /// @brief Notes scenes as they get events; lets every event through.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(event);
        const auto *scene = qobject_cast<const QGraphicsScene *>(watched);
        if (scene && !m_watched.contains(scene)) {
            m_watched.insert(scene);
            connect(scene, &QGraphicsScene::focusItemChanged, this,
                    [](QGraphicsItem *, QGraphicsItem *, Qt::FocusReason reason) {
                        Gui::focusMayHaveChanged(reason);
                    });
            connect(scene, &QObject::destroyed, this, [this, scene] { m_watched.remove(scene); });
        }
        return false;
    }

private:
    QSet<const QGraphicsScene *> m_watched; ///< Scenes already connected.
};

} // namespace

void install()
{
    ObjectTree::addChildrenProvider(QStringLiteral("sonde.graphicsview"), graphicsChildren);
    if (QCoreApplication *app = QCoreApplication::instance()) {
        auto *watcher = new SceneWatcher;
        watcher->setParent(app);
        Detail::installSondesEventFilter(app, watcher);
    }
}

QObject *objectFor(QGraphicsView *view, QGraphicsItem *item)
{
    if (QGraphicsObject *go = item->toGraphicsObject())
        return go;
    QObject *owner =
            item->parentItem() ? objectFor(view, item->parentItem()) : static_cast<QObject *>(view);
    return ObjectTree::standIn(owner, reinterpret_cast<quintptr>(item), factsFor(view, item));
}

std::optional<ItemInView> itemOf(QObject *object)
{
    if (auto *go = qobject_cast<QGraphicsObject *>(object)) {
        QGraphicsView *view = firstView(go);
        if (!view)
            return std::nullopt;
        return ItemInView{ view, go };
    }
    const auto key = ObjectTree::standInKey(object);
    if (!key)
        return std::nullopt;
    QGraphicsView *view = viewAbove(ObjectTree::standInParent(object));
    if (!view || !view->scene())
        return std::nullopt;
    // The key is made into a pointer only once the scene is known to hold an item at that
    // address: an item gone is simply not found (design 0042's rule).
    if (!isLive(view->scene(), *key))
        return std::nullopt;
    // NOLINTNEXTLINE(performance-no-int-to-ptr): the scene holds an item at this address
    return ItemInView{ view, reinterpret_cast<QGraphicsItem *>(*key) };
}

namespace {

/// @brief Where @p rect, in @p item's coordinates, is drawn in @p view's viewport.
/// @details Through the item's device transform, so an item that ignores transformations
///          is mapped as the view draws it, not as the zoom would (design 0092).
QRectF drawnIn(const QGraphicsView *view, const QGraphicsItem *item, const QRectF &rect)
{
    return item->deviceTransform(view->viewportTransform()).mapRect(rect);
}

/// @brief Where @p rect, in @p item's coordinates, is shown: through the first visible view
///        whose viewport it meets; else the first visible view; else the first (design 0092).
InViewport shownBy(const QObject *object, const QGraphicsItem *item, const QRectF &rect)
{
    InViewport out;
    const QGraphicsScene *scene = item->scene();
    if (!scene || scene->views().isEmpty()) {
        out.why = QStringLiteral("%1 is in no view").arg(ObjectTree::describeBrief(object));
        return out;
    }
    const QList<QGraphicsView *> views = scene->views();
    const QGraphicsView *chosen = nullptr;
    bool meets = false;
    for (const QGraphicsView *view : views) {
        if (!view->isVisible())
            continue;
        if (drawnIn(view, item, rect).intersects(QRectF(view->viewport()->rect()))) {
            chosen = view;
            meets = true;
            break;
        }
        if (!chosen)
            chosen = view;
    }
    if (!chosen)
        chosen = views.first();
    if (!meets && chosen->isVisible()) {
        out.why = QStringLiteral("%1 is outside the visible part of the view; scroll it into "
                                 "view first")
                          .arg(ObjectTree::describeBrief(object));
        return out;
    }
    // A hidden view: shownIn() says why it isn't shown.
    out.viewport = chosen->viewport();
    out.rect = drawnIn(chosen, item, rect);
    return out;
}

} // namespace

std::optional<InViewport> viewportGeometry(QObject *object)
{
    if (auto in = itemOf(object)) {
        if (!in->item->isVisible()) {
            InViewport out;
            out.why = QStringLiteral("%1 is hidden").arg(ObjectTree::describeBrief(object));
            return out;
        }
        return shownBy(object, in->item, in->item->boundingRect());
    }
    // A stand-in an application made below an item: its rectangle is in the item's
    // coordinates.
    const auto rect = ObjectTree::standInRect(object);
    QObject *owner = ObjectTree::standInParent(object);
    if (!rect || !owner)
        return std::nullopt;
    const auto in = itemOf(owner);
    if (!in)
        return std::nullopt;
    return shownBy(object, in->item, *rect);
}

QObjectList objectsAt(QGraphicsView *view, const QPointF &viewportPos)
{
    QObjectList out;
    const QList<QGraphicsItem *> under = view->items(viewportPos.toPoint());
    for (QGraphicsItem *item : under)
        out << objectFor(view, item);
    if (out.isEmpty())
        return out;
    // Below the topmost item, the deepest of the application's stand-ins under the point.
    const QPointF scenePos = view->mapToScene(viewportPos.toPoint());
    QObject *deepest = out.first();
    for (bool found = true; found;) {
        found = false;
        for (QObject *child : ObjectTree::children(deepest)) {
            const auto rect = ObjectTree::standInRect(child);
            const auto in = itemOf(deepest);
            if (rect && in && rect->contains(in->item->mapFromScene(scenePos))) {
                deepest = child;
                found = true;
                break;
            }
        }
    }
    if (deepest != out.first())
        out.prepend(deepest);
    return out;
}

QObjectList hoverAt(QGraphicsView *view, const QPointF &viewportPos)
{
    QObjectList out;
    for (QGraphicsItem *item : view->items(viewportPos.toPoint())) {
        if (item->acceptHoverEvents())
            out << objectFor(view, item);
    }
    return out;
}

std::optional<FocusStep> focusBelow(QObject *focus)
{
    if (auto *view = qobject_cast<QGraphicsView *>(focus)) {
        const QGraphicsScene *scene = view->scene();
        if (!scene || !scene->focusItem())
            return std::nullopt;
        return FocusStep{ objectFor(view, scene->focusItem()),
                          QStringLiteral("the scene's focus item") };
    }
    if (const auto *proxy = qobject_cast<const QGraphicsProxyWidget *>(focus);
        proxy && proxy->widget()) {
        QWidget *inside = proxy->widget()->focusWidget();
        return FocusStep{ inside ? inside : proxy->widget(),
                          QStringLiteral("the focus widget of the proxy's widget") };
    }
    return std::nullopt;
}

} // namespace Graphics

} // namespace Sonde
