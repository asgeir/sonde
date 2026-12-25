/// @file actiontools.cpp
/// @brief The action_list tool: the application's commands (QAction, Qt Quick Controls Action).

#include "inputtools_p.h"
#include "shownactions_p.h"
#include "server_p.h"

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QJsonArray>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtGui/QAction>
#include <QtGui/QKeySequence>
#include <QtGui/QShortcut>
#include <QtGui/QWindow>

#include <algorithm>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief Most objects action_list visits (a guard against huge trees).
constexpr int kMaxVisited = 50000;

/// @brief Most actions listed.
constexpr qsizetype kMaxListed = 500;

/// @brief @p text without mnemonic markers: "&Save" -> "Save", "R&&D" -> "R&D".
QString withoutMnemonic(QString text)
{
    text.replace(QStringLiteral("&&"), QStringLiteral("\x01"));
    text.remove(QLatin1Char('&'));
    text.replace(QStringLiteral("\x01"), QStringLiteral("&"));
    return text;
}

/// @brief A property of @p o as a string ("" if it has none).
QString stringProperty(const QObject *o, const char *name)
{
    const QVariant v = o->property(name);
    if (v.metaType() == QMetaType::fromType<QKeySequence>())
        return v.value<QKeySequence>().toString(QKeySequence::PortableText);
    return v.toString();
}

/// @brief A boolean property of @p o, or @p fallback if it has none.
bool boolProperty(const QObject *o, const char *name, bool fallback)
{
    const QVariant v = o->property(name);
    return v.isValid() ? v.toBool() : fallback;
}

/// @brief Whether @p o is an action this tool lists: a QAction (not a separator) or a
///        Qt Quick Controls Action (found by class name, so Quick needn't be linked).
bool isAction(const QObject *o)
{
    if (const auto *a = qobject_cast<const QAction *>(o))
        return !a->isSeparator();
    return o->inherits("QQuickAction");
}

/// @brief Every object reachable from the roots, hidden ones included, in breadth-first order.
///
/// Follows plain QObject children as well as the object tree's: Qt Quick's tree
/// shows only visual children (QQuickItem::childItems()), but an Action declared
/// inside an Item is a plain child of it. And the actions a widget shows, which may be
/// owned outside the tree.
QObjectList allObjects()
{
    QObjectList out;
    QSet<QObject *> seen;
    QObjectList queue = roots();
    for (qsizetype i = 0; i < queue.size() && out.size() < kMaxVisited; ++i) {
        QObject *o = queue.at(i);
        if (seen.contains(o))
            continue;
        seen.insert(o);
        out << o;
        queue << children(o);
        // An object of another thread's children are its thread's (design 0059).
        if (o->thread() == QThread::currentThread()) {
            queue << o->children();
            // What a menu, menu bar or tool bar shows, whoever owns it: KDE's actions
            // belong to a KActionCollection with no parent, outside the tree.
            queue << ShownActions::forObject(o);
        }
    }
    return out;
}

/// @brief Where @p action is shown: "File > Recent" for menus (from the menus' titles),
///        "toolbar mainToolBar" for tool bars, comma-separated if more than one.
QString location(const QAction *action)
{
    QStringList places;
    const QObjectList associated = action->associatedObjects();
    for (const QObject *o : associated) {
        if (o->inherits("QMenu")) {
            QStringList titles;
            for (const QObject *m = o; m && m->inherits("QMenu"); m = m->parent())
                titles.prepend(withoutMnemonic(stringProperty(m, "title")));
            places << titles.join(QStringLiteral(" > "));
        } else if (o->inherits("QToolBar")) {
            const QString name =
                    o->objectName().isEmpty() ? stringProperty(o, "windowTitle") : o->objectName();
            places << QStringLiteral("toolbar %1").arg(name).trimmed();
        }
    }
    places.removeDuplicates();
    return places.join(QStringLiteral(", "));
}

/// @brief Whether @p action is a menu's own entry (QMenu::menuAction(), which opens the menu):
///        QMenu creates it as its own child, with its title as the text. (Checked by class name
///        and property, so the Gui library needn't link Widgets.)
bool isMenuEntry(const QAction *action)
{
    const QObject *parent = action->parent();
    return parent && parent->inherits("QMenu") && stringProperty(parent, "title") == action->text();
}

/// @brief The window @p o belongs to: the first of its parents that is, or is shown
///        in, a window (a closed menu isn't, but its menu bar is), or nullptr.
QWindow *windowOf(QObject *o)
{
    for (QObject *p = o; p; p = p->parent()) {
        if (auto *w = qobject_cast<QWindow *>(p))
            return w;
        if (const auto where = Gui::objectGeometry(p); where && where->window)
            return where->window;
    }
    return nullptr;
}

/// @brief A Qt Quick shortcut property's value, a string or a QKeySequence::StandardKey, as key
///        sequences.
QList<QKeySequence> sequencesOf(const QVariant &v)
{
    if (v.metaType() == QMetaType::fromType<QKeySequence>())
        return { v.value<QKeySequence>() };
    if (v.metaType() == QMetaType::fromType<int>())
        return QKeySequence::keyBindings(static_cast<QKeySequence::StandardKey>(v.toInt()));
    if (v.toString().isEmpty())
        return { };
    return { QKeySequence::fromString(v.toString(), QKeySequence::PortableText) };
}

/// @brief The shortcuts of @p o: a QAction, a QShortcut, a Qt Quick Controls Action or a Qt
///        Quick Shortcut.
QList<QKeySequence> shortcutsOf(const QObject *o)
{
    if (const auto *a = qobject_cast<const QAction *>(o))
        return a->shortcuts();
    if (const auto *s = qobject_cast<const QShortcut *>(o))
        return s->keys();
    if (!o->inherits("QQuickShortcut"))
        return sequencesOf(o->property("shortcut"));
    QList<QKeySequence> out = sequencesOf(o->property("sequence"));
    const QVariantList more = o->property("sequences").toList();
    for (const QVariant &v : more)
        out << sequencesOf(v);
    return out;
}

/// @brief Whether @p o is something that a shortcut triggers.
bool takesShortcut(const QObject *o)
{
    return isAction(o) || qobject_cast<const QShortcut *>(o) || o->inherits("QQuickShortcut");
}

/// @brief The action_list entry for @p o.
QJsonObject describeAction(QObject *o)
{
    const auto *action = qobject_cast<const QAction *>(o);
    const QString text = withoutMnemonic(stringProperty(o, "text"));
    const QString shortcut = stringProperty(o, "shortcut");
    const QString where = action ? location(action) : QString();
    const bool enabled = boolProperty(o, "enabled", true);
    const bool visible = boolProperty(o, "visible", true);
    const bool checkable = boolProperty(o, "checkable", false);
    const bool checked = boolProperty(o, "checked", false);

    QJsonObject json{ { QStringLiteral("id"), idFor(o) },
                      { QStringLiteral("class"),
                        QString::fromLatin1(o->metaObject()->className()) },
                      { QStringLiteral("text"), text },
                      { QStringLiteral("enabled"), enabled },
                      { QStringLiteral("visible"), visible } };
    if (!o->objectName().isEmpty())
        json.insert(QStringLiteral("objectName"), o->objectName());
    if (!shortcut.isEmpty())
        json.insert(QStringLiteral("shortcut"), shortcut);
    if (!where.isEmpty())
        json.insert(QStringLiteral("location"), where);
    if (checkable)
        json.insert(QStringLiteral("checked"), checked);
    return json;
}

/// @brief Whether @p o passes the "window" and "text" filters.
bool matches(QObject *o, const QWindow *window, const QString &text)
{
    if (!text.isEmpty()
        && !withoutMnemonic(stringProperty(o, "text")).contains(text, Qt::CaseInsensitive))
        return false;
    return !window || windowOf(o) == window;
}

/// @brief The action_list tool.
ToolResult listActions(const QJsonObject &args)
{
    const QWindow *window = nullptr;
    if (args.contains(QStringLiteral("window"))) {
        const auto found = Gui::findWindow(args.value(QStringLiteral("window")).toString());
        if (!found)
            return ToolResult::error(found.error().message);
        window = *found;
    }
    const QString text = args.value(QStringLiteral("text")).toString();

    QJsonArray list;
    qsizetype found = 0;
    for (QObject *o : allObjects()) {
        if (!isAction(o) || !matches(o, window, text))
            continue;
        if (const auto *a = qobject_cast<const QAction *>(o); a && isMenuEntry(a))
            continue;
        if (stringProperty(o, "text").isEmpty() && stringProperty(o, "shortcut").isEmpty())
            continue; // nothing to call it by, e.g. an untitled tool bar's toggleViewAction()
        if (++found > kMaxListed)
            continue;
        list.append(describeAction(o));
    }
    QString message;
    if (list.isEmpty()) {
        message = QStringLiteral("No actions found (only actions owned by objects in the object "
                                 "tree, or shown in its menus and tool bars, are listed).");
    } else if (found > kMaxListed) {
        message = QStringLiteral("%1 more not listed: filter with 'text' or 'window'.")
                          .arg(found - kMaxListed);
    }
    return ToolResult::structured({ { QStringLiteral("actions"), list } }).setMessage(message);
}

} // namespace

QObject *Input::actionWithShortcut(QKeyCombination combination, const QWindow *window)
{
    QObject *elsewhere = nullptr;
    for (QObject *o : allObjects()) {
        if (!isAction(o) || !boolProperty(o, "enabled", true)
            || !shortcutsOf(o).contains(QKeySequence(combination)))
            continue;
        if (const auto *a = qobject_cast<const QAction *>(o); a && isMenuEntry(a))
            continue;
        if (windowOf(o) == window)
            return o;
        if (!elsewhere)
            elsewhere = o;
    }
    return elsewhere;
}

QObjectList Input::objectsWithShortcut(const QKeySequence &keys)
{
    QObjectList out;
    for (QObject *o : allObjects()) {
        if (o->thread() != QThread::currentThread() || !takesShortcut(o)
            || !shortcutsOf(o).contains(keys)) {
            continue;
        }
        if (const auto *a = qobject_cast<const QAction *>(o); !a || !isMenuEntry(a))
            out << o;
    }
    return out;
}

void installActionTools(Server &server)
{
    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral("Menu, toolbar and shortcut commands are actions (QAction, or Action in "
                           "Qt Quick Controls): action_list "
                           "lists them with their menu path, shortcut and state. Run one with "
                           "object_invoke {object: <id>, method: "
                           "'trigger'}, or with input_keys and its shortcut; click through the "
                           "menus instead when the menus themselves "
                           "are what you are testing."),
            ToolProfile::Observe);
    ToolDefinition def;
    def.name = QStringLiteral("action_list");
    def.title = QStringLiteral("List actions");
    def.description = QStringLiteral(
            "List the application's commands (QAction, Qt Quick Controls Action), closed "
            "menus' too, with id, text, shortcut, menu path (location) and state. Read the text "
            "before triggering anything that deletes, quits or "
            "overwrites.");
    def.inputSchema = Schema::object({
            { QStringLiteral("text"),
              Schema::property(JsonType::String,
                               QStringLiteral("Only those whose text has this.")) },
            { QStringLiteral("window"),
              Schema::property(JsonType::String, QStringLiteral("Window.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, listActions);
}

} // namespace Sonde
