/// @file guiintegration.cpp
/// @brief GuiIntegration registry and the Gui window helpers.

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>

#include "guiintegration_p.h"
#include "threadcheck_p.h"

#include <QtCore/QAbstractItemModel>
#include <QtGui/QGuiApplication>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtGui/QWindow>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace Sonde {

GuiIntegration::~GuiIntegration() = default;

namespace Gui {

namespace {

/// @brief The registered integrations, in registration order.
std::vector<std::unique_ptr<GuiIntegration>> &integrations()
{
    static std::vector<std::unique_ptr<GuiIntegration>> list;
    return list;
}

/// @brief Whether @p result is an answer (a value or a failure), not "not handled".
template <typename T>
bool answered(const Expected<T> &result)
{
    return result.has_value() || result.error().kind != ErrorKind::NotHandled;
}

/// @brief Asks every integration, in order, with @p hook, and returns the first answer:
///        a value or a failure. notHandled() if none handles it.
template <typename Hook>
auto ask(Hook hook) -> decltype(hook(std::declval<GuiIntegration &>()))
{
    for (const auto &i : integrations()) {
        auto result = hook(*i);
        if (answered(result))
            return result;
    }
    return notHandled();
}

/// @brief Whether @p w is an ordinary window (not a popup, tooltip, ...).
bool isNormalWindow(const QWindow *w)
{
    const Qt::WindowType type = w->type();
    return type == Qt::Window || type == Qt::Dialog || type == Qt::Sheet || type == Qt::Tool;
}

/// @brief Registers the GUI roots/children providers with ObjectTree once.
void ensureObjectTreeProviders()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    ObjectTree::addRootsProvider(QStringLiteral("gui"), [] {
        QObjectList roots;
        for (QWindow *w : QGuiApplication::topLevelWindows())
            roots << objectForWindow(w);
        return roots;
    });
    ObjectTree::addChildrenProvider(
            QStringLiteral("gui"), [](QObject *o) -> std::optional<QObjectList> {
                auto c = ask([o](GuiIntegration &i) { return i.children(o); });
                if (c)
                    return *std::move(c);
                return std::nullopt;
            });
}

} // namespace

void registerIntegration(std::unique_ptr<GuiIntegration> integration)
{
    SONDE_CHECK_GUI_THREAD();
    ensureObjectTreeProviders();
    auto &list = integrations();
    for (auto &existing : list) {
        if (existing->name() == integration->name()) {
            existing = std::move(integration);
            return;
        }
    }
    list.push_back(std::move(integration));
}

QList<QWindow *> visibleWindows()
{
    SONDE_CHECK_GUI_THREAD();
    ensureObjectTreeProviders();
    QList<QWindow *> list;
    for (QWindow *w : QGuiApplication::topLevelWindows()) {
        if (w->isVisible())
            list << w;
    }
    return list;
}

QObject *objectForWindow(QWindow *window)
{
    SONDE_CHECK_GUI_THREAD();
    const auto o = ask([window](GuiIntegration &i) { return i.objectForWindow(window); });
    return o && *o ? *o : window;
}

Expected<ScreenRect> objectGeometry(QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    auto where = ask([object](GuiIntegration &i) { return i.objectGeometry(object); });
    if (answered(where))
        return where;
    if (auto *w = qobject_cast<QWindow *>(object))
        return ScreenRect{ w, QRectF(QPointF(0, 0), QSizeF(w->size())) };
    return failure(QStringLiteral("No integration knows where %1 is on screen")
                           .arg(ObjectTree::describeBrief(object)));
}

namespace {

/// @brief How many windows drawn inside one another hit-testing goes into: a guard.
constexpr int kMaxEmbedding = 4;

/// @brief The deepest object at @p pos in @p window, from the integrations, without going
///        into a window drawn inside it.
QObject *objectAtHere(QWindow *window, const QPointF &pos)
{
    const auto o = ask([window, pos](GuiIntegration &i) { return i.objectAt(window, pos); });
    return o ? *o : nullptr;
}

/// @brief The window drawn inside @p object (design 0065), and @p pos moved into it; none if
///        it has none.
std::optional<std::pair<QWindow *, QPointF>> intoEmbedded(QObject *object, const QPointF &pos)
{
    if (!object)
        return std::nullopt;
    const auto e = ask([object](GuiIntegration &i) { return i.embeddedWindow(object); });
    if (!e || !e->window)
        return std::nullopt;
    return std::make_pair(e->window, pos - e->rect.topLeft());
}

/// @brief @p list for @p pos in @p window, with what a window drawn inside the object there
///        gives first (it is on top), down to @p depth windows deep.
template <typename Hook>
QObjectList withEmbedded(QWindow *window, const QPointF &pos, Hook hook, int depth = 0)
{
    const auto here = ask([window, pos, &hook](GuiIntegration &i) { return hook(i, window, pos); });
    QObjectList list = here ? *here : QObjectList();
    if (depth >= kMaxEmbedding)
        return list;
    if (const auto inner = intoEmbedded(objectAtHere(window, pos), pos))
        list = withEmbedded(inner->first, inner->second, hook, depth + 1) + list;
    return list;
}

} // namespace

QList<QObject *> Detail::hitsAt(QWindow *window, const QPointF &pos)
{
    QList<QObject *> hits;
    QObject *o = objectAtHere(window, pos);
    if (!o)
        return hits;
    hits << o;
    // Into a scene drawn inside it, such as a QQuickWidget's (design 0065).
    QPointF at = pos;
    for (int depth = 0; depth < kMaxEmbedding; ++depth) {
        const auto inner = intoEmbedded(o, at);
        if (!inner)
            break;
        QObject *deeper = objectAtHere(inner->first, inner->second);
        if (!deeper || deeper == inner->first)
            break; // nothing of its own there: the object that draws it is the answer
        hits << deeper;
        o = deeper;
        at = inner->second;
    }
    return hits;
}

QObject *objectAt(QWindow *window, const QPointF &pos)
{
    SONDE_CHECK_GUI_THREAD();
    const QList<QObject *> hits = Detail::hitsAt(window, pos);
    return hits.isEmpty() ? nullptr : hits.constLast();
}

QList<FocusStep> focusChain()
{
    SONDE_CHECK_GUI_THREAD();
    // Deeper than any real application nests views in proxies; a guard against a cycle.
    constexpr int kMaxFocusSteps = 8;
    QList<FocusStep> chain;
    QObject *focus = QGuiApplication::focusObject();
    if (!focus)
        return chain;
    chain.append({ focus,
                   QStringLiteral("the focus object of %1")
                           .arg(QGuiApplication::focusWindow()
                                        ? describeWindow(QGuiApplication::focusWindow())
                                        : QStringLiteral("no window")) });
    while (chain.size() < kMaxFocusSteps) {
        const auto below = ask([focus](GuiIntegration &i) { return i.focusBelow(focus); });
        if (!below || !below->object || below->object == focus)
            break;
        chain.append(*below);
        focus = below->object;
    }
    return chain;
}

QObjectList hoverAt(QWindow *window, const QPointF &pos)
{
    SONDE_CHECK_GUI_THREAD();
    return withEmbedded(window, pos, [](GuiIntegration &i, QWindow *w, const QPointF &p) {
        return i.hoverAt(w, p);
    });
}

QString hoverBlocker(QWindow *window, const QPointF &pos)
{
    SONDE_CHECK_GUI_THREAD();
    const auto why = ask([window, pos](GuiIntegration &i) { return i.hoverBlocker(window, pos); });
    return why ? *why : QString();
}

QObjectList objectsAt(QWindow *window, const QPointF &pos)
{
    SONDE_CHECK_GUI_THREAD();
    return withEmbedded(window, pos, [](GuiIntegration &i, QWindow *w, const QPointF &p) {
        return i.objectsAt(w, p);
    });
}

Expected<QImage> grabWindow(QWindow *window)
{
    SONDE_CHECK_GUI_THREAD();
    auto image = ask([window](GuiIntegration &i) { return i.grabWindow(window); });
    if (image && !image->isNull())
        return image;
    // Generic fallback, also for an integration that couldn't render it: ask the platform.
    // This may need screen-recording permission (macOS) and does not work for occluded
    // windows everywhere.
    if (QScreen *screen = window->screen()) {
        const QPixmap pm = screen->grabWindow(window->winId());
        if (!pm.isNull())
            return pm.toImage();
    }
    QString why = QStringLiteral("no integration handles this window type");
    if (image) { // an integration handled it, but rendered nothing
        why = QStringLiteral("its integration rendered an empty image");
    } else if (answered(image)) {
        why = image.error().message;
    }
    return failure(QStringLiteral("Could not grab %1 (%2, and the platform grab failed)")
                           .arg(describeWindow(window), why));
}

QString describeWindow(QWindow *w)
{
    SONDE_CHECK_GUI_THREAD();
    // The id of what the tree shows for the window, so a window has one id in a session
    // (design 0056); the QWindow's own id still finds it.
    const QObject *shown = objectForWindow(w);
    QString s = ObjectTree::idFor(shown) + QLatin1Char(' ')
            + QString::fromLatin1(shown->metaObject()->className());
    if (!w->title().isEmpty())
        s += QStringLiteral(" \"%1\"").arg(w->title());
    return s;
}

namespace {

/// @brief The window to use when none is named: focus window, modal window,
///        first visible normal window, or any visible window.
QWindow *defaultWindow(const QList<QWindow *> &visible)
{
    // Windows a client opened with ui_open are never the default target.
    QWindow *focus = QGuiApplication::focusWindow();
    if (focus && focus->property("sondeCreatedWindow").toBool() && focus->transientParent())
        focus = focus->transientParent();
    if (focus)
        return focus;
    if (QWindow *w = QGuiApplication::modalWindow())
        return w;
    const auto normal = std::find_if(visible.cbegin(), visible.cend(), [](const QWindow *w) {
        return isNormalWindow(w) && !w->property("sondeCreatedWindow").toBool();
    });
    if (normal != visible.cend())
        return *normal;
    return visible.isEmpty() ? nullptr : visible.constFirst();
}

/// @brief The first of @p windows for which @p matches is true, or nullptr.
template <typename Predicate>
QWindow *firstWindow(const QList<QWindow *> &windows, Predicate matches)
{
    const auto it = std::find_if(windows.cbegin(), windows.cend(), matches);
    return it == windows.cend() ? nullptr : *it;
}

/// @brief A window named by id, exact title, objectName or partial title (in that order).
QWindow *windowByName(const QString &s, const QList<QWindow *> &visible)
{
    if (s.startsWith(QLatin1Char('@'))) {
        return firstWindow(QGuiApplication::allWindows(), [&s](QWindow *w) {
            return ObjectTree::idFor(w) == s || ObjectTree::idFor(objectForWindow(w)) == s;
        });
    }
    if (QWindow *w = firstWindow(visible, [&s](const QWindow *c) {
            return c->title().compare(s, Qt::CaseInsensitive) == 0;
        }))
        return w;
    if (QWindow *w = firstWindow(visible, [&s](QWindow *c) {
            return c->objectName() == s || objectForWindow(c)->objectName() == s;
        }))
        return w;
    return firstWindow(visible, [&s](const QWindow *w) {
        return w->title().contains(s, Qt::CaseInsensitive);
    });
}

/// @brief The window that shows the object named by object spec @p s.
Expected<QWindow *> windowOfObject(const QString &s)
{
    const auto o = ObjectTree::find(s);
    if (!o)
        return Unexpected(o.error());
    const auto where = objectGeometry(*o);
    if (where && where->window)
        return where->window;
    QString why = QStringLiteral("%1 is not inside a visible window").arg(ObjectTree::describe(*o));
    if (!where)
        why += QStringLiteral(": ") + where.error().message;
    return failure(why);
}

} // namespace

Expected<QWindow *> findWindow(const QString &spec)
{
    SONDE_CHECK_GUI_THREAD();
    ensureObjectTreeProviders();
    const QString s = spec.trimmed();
    const QList<QWindow *> visible = visibleWindows();

    if (s.isEmpty()) {
        if (QWindow *w = defaultWindow(visible))
            return w;
        return failure(QStringLiteral("The application has no visible windows"));
    }
    if (QWindow *w = windowByName(s, visible))
        return w;
    auto inside = windowOfObject(s);
    if (inside)
        return inside;
    QStringList names;
    for (QWindow *w : visible)
        names << describeWindow(w);
    return failure(QStringLiteral("No window matches '%1' (%2). Visible windows: %3")
                           .arg(s, inside.error().message,
                                names.isEmpty() ? QStringLiteral("none")
                                                : names.join(QStringLiteral("; "))));
}

QAbstractItemModel *modelFor(QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    if (!object)
        return nullptr;
    if (auto *m = qobject_cast<QAbstractItemModel *>(object))
        return m;
    if (const auto m = ask([object](GuiIntegration &i) { return i.model(object); }); m && *m)
        return *m;
    return qobject_cast<QAbstractItemModel *>(object->property("model").value<QObject *>());
}

Expected<ScreenRect> cellGeometry(QObject *view, const QModelIndex &index, ScrollToCell scroll)
{
    SONDE_CHECK_GUI_THREAD();
    auto where = ask([view, &index, scroll](GuiIntegration &i) {
        return i.cellGeometry(view, index, scroll);
    });
    if (answered(where))
        return where;
    return failure(QStringLiteral("No integration knows where the cells of %1 are")
                           .arg(ObjectTree::describeBrief(view)));
}

Expected<bool> isExpanded(QObject *view, const QModelIndex &index)
{
    SONDE_CHECK_GUI_THREAD();
    auto expanded = ask([view, &index](GuiIntegration &i) { return i.isExpanded(view, index); });
    if (answered(expanded))
        return expanded;
    return failure(QStringLiteral("No integration knows whether %1 shows a tree")
                           .arg(ObjectTree::describeBrief(view)));
}

Expected<QObject *> createHandoverPanel(QWindow *window, QObject *state)
{
    SONDE_CHECK_GUI_THREAD();
    auto panel = ask(
            [window, state](GuiIntegration &i) { return i.createHandoverPanel(window, state); });
    if (answered(panel))
        return panel;
    return failure(QStringLiteral("No integration can show the hand-over panel in %1")
                           .arg(describeWindow(window)));
}

bool isHandoverPanel(const QObject *object)
{
    for (const QObject *o = object; o; o = o->parent()) {
        if (o->property("sondeHandoverPanel").toBool())
            return true;
    }
    return false;
}

Expected<ScreenRect> headerGeometry(QObject *view, Qt::Orientation orientation, int section,
                                    ScrollToCell scroll)
{
    SONDE_CHECK_GUI_THREAD();
    auto where = ask([view, orientation, section, scroll](GuiIntegration &i) {
        return i.headerGeometry(view, orientation, section, scroll);
    });
    if (answered(where))
        return where;
    return failure(QStringLiteral("No integration knows where the header sections of %1 are")
                           .arg(ObjectTree::describeBrief(view)));
}

Expected<QJsonObject> layoutInfo(QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    auto info = ask([object](GuiIntegration &i) { return i.layoutInfo(object); });
    if (answered(info))
        return info;
    return failure(QStringLiteral("No integration knows the layout of %1")
                           .arg(ObjectTree::describeBrief(object)));
}

Expected<OverflowFacts> overflowFacts(QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    auto facts = ask([object](GuiIntegration &i) { return i.overflowFacts(object); });
    if (answered(facts))
        return facts;
    return failure(QStringLiteral("No integration knows how %1 may overflow")
                           .arg(ObjectTree::describeBrief(object)));
}

QList<OpenPopup> openPopups(QObject *root)
{
    SONDE_CHECK_GUI_THREAD();
    QList<OpenPopup> all;
    for (const auto &i : integrations())
        all << i->openPopups(root);
    return all;
}

QObjectList movingViews(QWindow *window)
{
    SONDE_CHECK_GUI_THREAD();
    QObjectList all;
    for (const auto &i : integrations())
        all << i->movingViews(window);
    return all;
}

QJsonObject appInfo()
{
    SONDE_CHECK_GUI_THREAD();
    QJsonObject all;
    for (const auto &i : integrations()) {
        const QJsonObject fields = i->appInfo();
        for (auto it = fields.begin(); it != fields.end(); ++it)
            all.insert(it.key(), it.value());
    }
    return all;
}

} // namespace Gui
} // namespace Sonde
