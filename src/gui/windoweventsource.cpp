/// @file windoweventsource.cpp
/// @brief The `windows` event source, and signal_watch's `visibility` (design 0151).

#include "windoweventsource_p.h"
#include "eventfilters_p.h"

#include "eventsource_p.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaEnum>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>

#include <algorithm>
#include <cstdint>
#include <utility>

namespace Sonde {

namespace {

/// @brief What happened to a window or widget.
using What = Detail::VisibilityChange::What;

/// @brief Every `windows` source, for setWidgetHooks().
QList<QPointer<WindowEventSource>> &sources()
{
    static QList<QPointer<WindowEventSource>> list;
    return list;
}

/// @brief Sonde::Widgets' answers; none without it.
WidgetHooks &widgetHooks()
{
    static WidgetHooks hooks;
    return hooks;
}

/// @brief The facts of @p widget.
WidgetFacts factsOf(const QObject *widget)
{
    return widgetHooks().facts ? widgetHooks().facts(widget) : WidgetFacts{ };
}

/// @brief The classes of @p object, its own first, up to the first of Qt's.
QStringList classesOf(const QObject *object)
{
    QStringList classes;
    for (const QMetaObject *mo = object->metaObject(); mo; mo = mo->superClass()) {
        classes << QString::fromLatin1(mo->className());
        if (mo == &QObject::staticMetaObject || classes.last() == QLatin1StringView("QWidget"))
            break;
    }
    return classes;
}

/// @brief The class of Qt's that @p object is of, or inherits: an application's class may leave
///        the handler to it, and isn't what is named as Qt's.
const QMetaObject *qtClassOf(const QObject *object)
{
    const QMetaObject *mo = object->metaObject();
    const auto isQts = [](const char *name) {
        return name[0] == 'Q' && name[1] >= 'A' && name[1] <= 'Z';
    };
    while (mo->superClass() && !isQts(mo->className()))
        mo = mo->superClass();
    return mo;
}

/// @brief The widgets' function that handles input events of type @p type.
QString handlerName(QEvent::Type type)
{
    switch (type) {
    case QEvent::MouseButtonPress:
        return QStringLiteral("mousePressEvent()");
    case QEvent::MouseButtonRelease:
        return QStringLiteral("mouseReleaseEvent()");
    case QEvent::MouseButtonDblClick:
        return QStringLiteral("mouseDoubleClickEvent()");
    case QEvent::KeyPress:
        return QStringLiteral("keyPressEvent()");
    case QEvent::KeyRelease:
        return QStringLiteral("keyReleaseEvent()");
    default:
        return QStringLiteral("wheelEvent()");
    }
}

/// @brief @p object described, by the class it had before its destructor ran.
QString describedAs(const QObject *object, const QString &className)
{
    QString text = ObjectTree::idFor(object) + QLatin1Char(' ') + className;
    if (const QString name = object->objectName(); !name.isEmpty())
        text += QLatin1Char('#') + name;
    return text;
}

/// @brief Whether @p object is no longer of the class @p name, as in its destructor. One that QML
///        gave a class of its own meanwhile still is.
bool lost(const QObject *object, const QString &name)
{
    for (const QMetaObject *mo = object->metaObject(); mo; mo = mo->superClass()) {
        if (QLatin1StringView(mo->className()) == name)
            return false;
    }
    return true;
}

/// @brief The name of @p type: "Dialog".
QString typeName(Qt::WindowType type)
{
    // Every type is within Qt::WindowType_Mask, a byte, which converts to the int that Qt 6.8
    // takes and to the quint64 of later ones.
    const auto value = static_cast<std::uint8_t>(type);
    return QString::fromLatin1(QMetaEnum::fromType<Qt::WindowType>().valueToKey(value));
}

/// @brief Whether @p object is a window of Qt's that isn't the application's to see: a widget's
///        own QWindow, whose widget is reported, or the picture that follows a drag.
bool isInternalWindow(const QObject *object)
{
    return object->inherits("QWidgetWindow") || object->inherits("QShapedPixmapWindow");
}

/// @brief The schema of the events' data, as report() makes it.
QJsonObject dataSchema()
{
    const auto text = [](const QString &what) { return Schema::property(JsonType::String, what); };
    QJsonObject properties{
        { QStringLiteral("object"), text(QStringLiteral("The window's id.")) },
        { QStringLiteral("class"), text(QStringLiteral("Its class.")) },
        { QStringLiteral("title"), text(QStringLiteral("Its title, if it has one.")) },
        { QStringLiteral("type"),
          text(QStringLiteral("Its window type, as Qt names it: Window, Dialog, Popup, ...")) },
        { QStringLiteral("deleteLater"),
          Schema::property(JsonType::Boolean,
                           QStringLiteral("Deleted from the event loop, after deleteLater().")) },
        { QStringLiteral("through"), Detail::throughProperty() }
    };
    const QJsonObject stack = Detail::eventStackProperties();
    for (auto it = stack.begin(); it != stack.end(); ++it)
        properties.insert(it.key(), it.value());
    return Detail::closedObject(
            properties,
            { QStringLiteral("object"), QStringLiteral("class"), QStringLiteral("type") },
            QStringLiteral("By category: \"shown\", \"hidden\", or \"deleted\" while visible."));
}

} // namespace

WindowEventSource::WindowEventSource(QObject *parent)
    : EventSource(QStringLiteral("windows"),
                  QStringLiteral("windows shown, hidden and deleted, and by which code"), parent)
{
    Detail::setEventDataSchema(this, dataSchema());
    sources().append(this);
    if (QCoreApplication *app = QCoreApplication::instance())
        Detail::installSondesEventFilter(app, this);
    noteVisibleWindows();
}

void WindowEventSource::noteVisibleWindows()
{
    QObjectList windows;
    if (widgetHooks().windows)
        windows = widgetHooks().windows();
    for (QWindow *window : QGuiApplication::allWindows())
        windows << window;
    for (QObject *window : std::as_const(windows)) {
        const bool visible = window->isWidgetType()
                ? factsOf(window).visible
                : qobject_cast<const QWindow *>(window)->isVisible();
        if (visible && isReported(window))
            m_windows.insert(window, remembered(window));
    }
}

bool WindowEventSource::eventFilter(QObject *watched, QEvent *event)
{
    const void *const below = SONDE_RETURN_ADDRESS();
    switch (event->type()) {
    case QEvent::ShowToParent:
        if (watched->isWidgetType())
            widgetShown(watched, true, below);
        break;
    case QEvent::HideToParent:
        if (watched->isWidgetType())
            hidden(watched, below);
        break;
    case QEvent::Show:
        if (event->spontaneous()) // minimised and restored, by the window system
            break;
        if (watched->isWindowType()) {
            quickShown(watched, below);
        } else if (!m_watches.empty() && watched->isWidgetType()) {
            widgetShown(watched, false, below);
        }
        break;
    case QEvent::Hide:
        if (event->spontaneous())
            break;
        if (watched->isWindowType()) {
            hidden(watched, below);
        } else if (watched->isWidgetType() && !factsOf(watched).isWindow) {
            m_visible.remove(watched); // a window's HideToParent does it
        }
        break;
    case QEvent::Destroy:
        if (watched->isWidgetType())
            widgetDestroyed(watched, below);
        break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::Wheel:
        if (watched->isWidgetType())
            inputDelivered(watched, event->type(), below);
        break;
    case QEvent::DeferredDelete:
        if (watched->isWidgetType() || watched->isWindowType())
            m_deletedLater = watched;
        break;
    default:
        break;
    }
    return false;
}

bool WindowEventSource::isReported(QObject *object)
{
    if (Gui::isHandoverPanel(object))
        return false;
    if (object->isWidgetType()) {
        const WidgetFacts facts = factsOf(object);
        return facts.isWindow && !facts.offScreen && facts.type != Qt::ToolTip;
    }
    const auto *window = qobject_cast<const QWindow *>(object);
    // A window inside another is part of it.
    return window && !window->parent() && window->type() != Qt::ToolTip
            && !isInternalWindow(object);
}

WindowEventSource::Window WindowEventSource::remembered(QObject *window)
{
    const bool widget = window->isWidgetType();
    const Qt::WindowType type =
            widget ? factsOf(window).type : qobject_cast<const QWindow *>(window)->type();
    return { classesOf(window), ObjectTree::describeBrief(window),
             window->property(widget ? "windowTitle" : "title").toString(), typeName(type) };
}

std::optional<Detail::EventStack> WindowEventSource::stack(const void *below, const QObject *object,
                                                           const QStringList &classes) const
{
    if (!Detail::stacksWanted(this)->load())
        return std::nullopt;
    std::optional<Detail::EventStack> taken = Detail::EventStack::take(below, object, { }, classes);
    if (taken && m_input) {
        taken->setHandler(*m_input, m_inputHandler);
    }
    return taken;
}

void WindowEventSource::inputDelivered(const QObject *receiver, QEvent::Type type,
                                       const void *below)
{
    m_input.reset();
    if (!Detail::stacksWanted(this)->load())
        return;
    // Not the class itself, which a plugin may take with it.
    m_inputHandler = QLatin1StringView(qtClassOf(receiver)->className()) + QStringLiteral("::")
            + handlerName(type);
    m_input = Detail::EventStack::take(below, receiver);
}

QList<int> WindowEventSource::watchesOf(const QObject *object) const
{
    QList<int> ids;
    if (m_watches.empty() || Gui::isHandoverPanel(object))
        return ids;
    for (const auto &[id, watch] : m_watches) {
        const QObject *o = object;
        while (o && o != watch.root)
            o = o->parent();
        if (o)
            ids << id;
    }
    return ids;
}

void WindowEventSource::widgetShown(QObject *widget, bool itself, const void *below)
{
    const QList<int> watches = watchesOf(widget);
    const WidgetFacts facts = factsOf(widget);
    if (!watches.isEmpty() && facts.visible)
        m_visible.insert(widget, classesOf(widget));
    if (!itself)
        return;
    std::optional<Window> window;
    if (facts.isWindow && !m_windows.contains(widget) && isReported(widget)) {
        window = remembered(widget);
        m_windows.insert(widget, *window);
    }
    // Shown for the first time with what it is in, a widget isn't itself shown.
    const bool explicitly = facts.isWindow || facts.explicitly;
    if (!window && (watches.isEmpty() || !explicitly))
        return;
    Detail::VisibilityChange change;
    change.object = ObjectTree::idFor(widget);
    change.description = ObjectTree::describeBrief(widget);
    change.parentHidden = !facts.parentVisible;
    change.stack = stack(below, widget, { });
    report(change, window, watches);
}

void WindowEventSource::quickShown(QObject *window, const void *below)
{
    if (isInternalWindow(window) || m_windows.contains(window))
        return;
    const QList<int> watches = watchesOf(window);
    const bool reported = isReported(window);
    if (!reported && watches.isEmpty())
        return;
    const Window known = remembered(window);
    if (reported)
        m_windows.insert(window, known);
    Detail::VisibilityChange change;
    change.object = ObjectTree::idFor(window);
    change.description = known.description;
    change.stack = stack(below, window, { });
    report(change, reported ? std::optional(known) : std::nullopt, watches);
}

void WindowEventSource::hidden(QObject *object, const void *below)
{
    const auto known = m_windows.constFind(object);
    std::optional<Window> window;
    if (known != m_windows.constEnd()) {
        window = *known;
        m_windows.erase(known);
    }
    if (!window && isInternalWindow(object))
        return;
    const QList<int> watches = watchesOf(object);
    const QStringList visible = m_visible.take(object);
    if (!window && watches.isEmpty())
        return;
    // In its destructor, it has only the classes of Qt's that are left of it.
    QStringList classes = window ? window->classes : visible;
    if (classes.isEmpty())
        classes = classesOf(object);
    Detail::VisibilityChange change;
    change.what = What::Hidden;
    change.object = ObjectTree::idFor(object);
    change.description = describedAs(object, classes.constFirst());
    change.stack = stack(below, object, classes);
    const bool deleted = lost(object, classes.constFirst())
            || (change.stack && change.stack->named()->destroying());
    if (deleted) {
        change.what = What::Deleted;
        addDeletion(object, { std::move(change), object->parent(), window, watches, false });
        return;
    }
    if (window) {
        window->title =
                object->property(object->isWidgetType() ? "windowTitle" : "title").toString();
    }
    change.description = ObjectTree::describeBrief(object);
    change.parentHidden = object->isWidgetType() && !factsOf(object).parentVisible;
    report(change, window, watches);
}

void WindowEventSource::widgetDestroyed(QObject *widget, const void *below)
{
    const QStringList classes = m_visible.take(widget);
    std::optional<Window> window;
    if (const auto known = m_windows.constFind(widget); known != m_windows.constEnd()) {
        window = *known;
        m_windows.erase(known);
    }
    if (window || !classes.isEmpty()) {
        const QStringList &own = window ? window->classes : classes;
        Detail::VisibilityChange change;
        change.what = What::Deleted;
        change.object = ObjectTree::idFor(widget);
        change.description = describedAs(widget, own.constFirst());
        change.stack = stack(below, widget, own);
        addDeletion(widget,
                    { std::move(change), widget->parent(), window, watchesOf(widget), false });
    }
    if (const auto it = m_deletions.find(widget); it != m_deletions.end())
        it->gone = true;
    if (!m_deletions.isEmpty())
        settleDeletions(widget);
    if (m_deletedLater == widget)
        m_deletedLater = nullptr;
    // Its address may be another object's before the watch is ended.
    for (auto &[id, watch] : m_watches) {
        if (watch.root == widget)
            watch.root = nullptr;
    }
}

void WindowEventSource::addDeletion(QObject *object, Deletion deletion)
{
    deletion.change.later = m_deletedLater == object;
    if (const auto it = m_deletions.constFind(object); it != m_deletions.constEnd()) {
        if (!it->gone)
            return; // its destructor hid it first, and that is reported
        reportDeletions(); // another object had its address
    }
    if (deletion.parent)
        m_inside.insert(deletion.parent, object);
    m_order << object;
    m_deletions.insert(object, std::move(deletion));
    if (m_scheduled)
        return;
    m_scheduled = true;
    // Once what it is in is deleted too, if it is: a parent's destructor deletes its children.
    QTimer::singleShot(0, this, &WindowEventSource::reportDeletions);
}

void WindowEventSource::settleDeletions(const QObject *parent)
{
    const QList<const QObject *> inside = m_inside.values(parent);
    m_inside.remove(parent);
    const auto outer = m_deletions.constFind(parent);
    const bool reported = outer != m_deletions.constEnd();
    const QList<int> watches = reported ? outer->watches : QList<int>{ };
    const bool window = reported && outer->window;
    const QObject *above = parent->parent();
    for (const QObject *object : inside) {
        const auto it = m_deletions.find(object);
        if (it == m_deletions.end())
            continue;
        it->watches.removeIf([&watches](int id) { return watches.contains(id); });
        if (window)
            it->window.reset();
        if (!it->window && it->watches.isEmpty()) {
            m_deletions.erase(it);
            continue;
        }
        it->parent = above;
        if (above)
            m_inside.insert(above, object);
    }
}

void WindowEventSource::reportDeletions()
{
    m_scheduled = false;
    // Whoever hears of these may delete more.
    QHash<const QObject *, Deletion> deletions = std::exchange(m_deletions, { });
    const QList<const QObject *> order = std::exchange(m_order, { });
    m_inside.clear();
    m_deletedLater = nullptr;
    for (const QObject *object : order) {
        // One that went with what it was in isn't there; one address may be there twice.
        if (deletions.contains(object)) {
            const Deletion deletion = deletions.take(object);
            report(deletion.change, deletion.window, deletion.watches);
        }
    }
}

void WindowEventSource::report(const Detail::VisibilityChange &change,
                               const std::optional<Window> &window, const QList<int> &watches)
{
    if (window) {
        QJsonObject data{ { QStringLiteral("object"), change.object },
                          { QStringLiteral("class"), window->classes.constFirst() },
                          { QStringLiteral("type"), window->type } };
        QString text = Detail::visibilityText(change);
        if (!window->title.isEmpty()) {
            data.insert(QStringLiteral("title"), window->title);
            text.replace(0, change.description.size(),
                         change.description + QStringLiteral(" \"%1\"").arg(window->title));
        }
        if (change.later)
            data.insert(QStringLiteral("deleteLater"), true);
        Detail::emitWithStack(this, LogLevel::Info, text, Detail::visibilityWord(change.what), data,
                              change.stack, Detail::QtsFunction::Named);
    }
    for (const int id : watches) {
        const auto it = m_watches.find(id);
        if (it == m_watches.end())
            continue;
        const Report told = it->second.report; // it may end the watch
        told(change);
    }
}

bool WindowEventSource::canWatch(const QObject *object) const
{
    return object->isWidgetType() ? widgetHooks().facts != nullptr : object->isWindowType();
}

void WindowEventSource::watch(int id, QObject *root, Report report)
{
    m_watches[id] = { root, std::move(report) };
    // What is visible already, for when it is deleted.
    QObjectList objects = root->findChildren<QObject *>();
    objects << root;
    for (const QObject *object : std::as_const(objects)) {
        if (object->isWidgetType() && factsOf(object).visible)
            m_visible.insert(object, classesOf(object));
    }
}

void WindowEventSource::unwatch(int id)
{
    if (!m_deletions.isEmpty())
        reportDeletions();
    m_watches.erase(id);
    if (m_watches.empty())
        m_visible.clear();
}

void Gui::setWidgetHooks(const WidgetHooks &hooks)
{
    widgetHooks() = hooks;
    for (const auto &source : std::as_const(sources())) {
        if (source)
            source->noteVisibleWindows();
    }
}

} // namespace Sonde
