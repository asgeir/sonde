/// @file shortcutmatch.cpp
/// @brief Which action a shortcut would trigger, as Qt itself matches it (design 0154).

// Sends keys to Qt's shortcut map through the function that Qt Test uses for it: like
// qt_handleKeyEvent(), it isn't public API, but Qt Test depends on it across Qt 6.

#include "inputtools_p.h"
#include "eventfilters_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QScopeGuard>
#include <QtGui/QAction>
#include <QtGui/QGuiApplication>
#include <QtGui/QShortcut>
#include <QtGui/QWindow>

QT_BEGIN_NAMESPACE
/// @brief QtGui entry point used by QtTest: offers a key to @p o as a ShortcutOverride, unless a
///        chord has begun, and then to the shortcut map; never sends a key press.
/// @return Whether the shortcut map used the key.
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k,
                                               Qt::KeyboardModifiers mods, const QString &text,
                                               bool autorep, ushort count);
QT_END_NAMESPACE

namespace Sonde {

using namespace ObjectTree;
using namespace Input;

namespace {

/// @brief Most times one shortcut is asked for, to find the objects that clash.
constexpr int kMaxAsked = 20;
/// @brief Most objects named of those that wouldn't be triggered.
constexpr qsizetype kMaxOthers = 5;
/// @brief Most widgets named that an action was added to.
constexpr qsizetype kMaxPlaces = 3;

/// @brief While it exists, takes each QEvent::Shortcut before anything else sees it.
class ShortcutTaker : public QObject
{
public:
    ShortcutTaker() { Detail::installSondesEventFilter(QCoreApplication::instance(), this); }
    ~ShortcutTaker() override
    {
        if (QCoreApplication *app = QCoreApplication::instance())
            app->removeEventFilter(this);
    }
    Q_DISABLE_COPY_MOVE(ShortcutTaker)

    /// @brief A shortcut event taken.
    struct Taken
    {
        QObject *owner = nullptr; ///< The action or shortcut it was for.
        int id = 0; ///< The shortcut's id in Qt's map.
        bool ambiguous = false; ///< Whether others match too, so that it wouldn't trigger.
    };

    /// @brief Offers @p keys to Qt's shortcut map only.
    /// @return Whether the map used the key.
    bool offer(QKeyCombination keys)
    {
        taken.reset();
        // The map's function sends its own ShortcutOverride first: here to nobody.
        QObject nobody;
        return qt_sendShortcutOverrideEvent(&nobody, 0, static_cast<int>(keys.key()),
                                            keys.keyboardModifiers(), { }, false, 1);
    }

    /// @brief Takes a shortcut event; lets every other event pass.
    bool eventFilter(QObject *receiver, QEvent *event) override
    {
        if (event->type() != QEvent::Shortcut)
            return false;
        const auto *shortcut = static_cast<const QShortcutEvent *>(event);
        taken = Taken{ receiver, shortcut->shortcutId(), shortcut->isAmbiguous() };
        return true;
    }

    std::optional<Taken> taken; ///< What the last offer() led to.
};

/// @brief The combinations of @p keys.
QList<QKeyCombination> combinationsOf(const QKeySequence &keys)
{
    QList<QKeyCombination> out;
    for (int i = 0; i < keys.count(); ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): QKeySequence has no at(); i < count()
        out << keys[static_cast<uint>(i)];
    }
    return out;
}

/// @brief Whether the focused object of @p window takes @p keys for itself, as a text field
///        does an editing key, before any shortcut is matched.
bool isKeptByFocus(QWindow *window, QKeyCombination keys)
{
    const int key = static_cast<int>(keys.key());
    QKeyEvent override(QEvent::ShortcutOverride, key, keys.keyboardModifiers(),
                       textForKey(key, keys.keyboardModifiers()));
    override.ignore();
    QCoreApplication::sendEvent(window, &override);
    return override.isAccepted();
}

/// @brief After @p first was taken as ambiguous for @p keys: every object that clashes, by
///        asking until it comes round again.
QObjectList clashing(ShortcutTaker &taker, const QList<QKeyCombination> &keys,
                     const ShortcutTaker::Taken &first)
{
    const auto ask = [&] {
        for (const QKeyCombination k : keys)
            taker.offer(k);
    };
    QObjectList objects{ first.owner };
    int asked = 1;
    for (; asked < kMaxAsked; ++asked) {
        ask();
        if (!taker.taken || taker.taken->id == first.id)
            break;
        if (!objects.contains(taker.taken->owner))
            objects << taker.taken->owner;
    }
    // Qt sends the event to each in turn. Asked once more than there are, it is one on: go
    // round, so that the next real press reaches the one it would have.
    if (taker.taken && taker.taken->id == first.id) {
        for (int i = 1; i < asked; ++i)
            ask();
    }
    return objects;
}

/// @brief describeBrief(), and for a shortcut without a name, what it belongs to.
QString nameOf(const QObject *shortcut)
{
    QString name = describeBrief(shortcut);
    if (qobject_cast<const QAction *>(shortcut) || !shortcut->objectName().isEmpty()
        || !shortcut->parent()) {
        return name;
    }
    return name + QStringLiteral(" of ") + describeBrief(shortcut->parent());
}

/// @brief The widgets, or the item, that @p shortcut is for.
QObjectList placesOf(const QObject *shortcut)
{
    if (const auto *action = qobject_cast<const QAction *>(shortcut))
        return action->associatedObjects();
    return shortcut->parent() ? QObjectList{ shortcut->parent() } : QObjectList{ };
}

/// @brief The shortcut context of @p shortcut: "WindowShortcut"; empty if it has none to read
///        (a Qt Quick Controls Action).
QString contextOf(const QObject *shortcut)
{
    std::optional<Qt::ShortcutContext> context;
    if (const auto *action = qobject_cast<const QAction *>(shortcut)) {
        context = action->shortcutContext();
    } else if (const auto *s = qobject_cast<const QShortcut *>(shortcut)) {
        context = s->context();
    } else if (const QVariant v = shortcut->property("context"); v.isValid()) {
        context = static_cast<Qt::ShortcutContext>(v.toInt()); // Qt Quick's Shortcut
    }
    if (!context)
        return { };
    switch (*context) {
    case Qt::WidgetShortcut:
        return QStringLiteral("WidgetShortcut");
    case Qt::WidgetWithChildrenShortcut:
        return QStringLiteral("WidgetWithChildrenShortcut");
    case Qt::ApplicationShortcut:
        return QStringLiteral("ApplicationShortcut");
    case Qt::WindowShortcut:
        break;
    }
    return QStringLiteral("WindowShortcut");
}

/// @brief The facts on why @p shortcut may not match now, for a person: "disabled; only with the
///        focus in QTextEdit#notes".
QString factsText(const QObject *shortcut)
{
    QStringList facts;
    if (!shortcut->property("enabled").toBool())
        facts << QStringLiteral("disabled");
    if (const QVariant visible = shortcut->property("visible");
        visible.isValid() && !visible.toBool())
        facts << QStringLiteral("not visible");
    const QObjectList places = placesOf(shortcut);
    QStringList named;
    for (const QObject *place : places.first(std::min(places.size(), kMaxPlaces)))
        named << describeBrief(place);
    if (places.size() > kMaxPlaces)
        named << QStringLiteral("%1 more").arg(places.size() - kMaxPlaces);
    const QString where = named.join(QStringLiteral(", "));
    const QString context = contextOf(shortcut);
    if (context == QLatin1StringView("ApplicationShortcut")) {
        facts << QStringLiteral("in the whole application");
    } else if (where.isEmpty()) {
        facts << QStringLiteral("added to no widget");
    } else if (context == QLatin1StringView("WidgetShortcut")) {
        facts << QStringLiteral("only with the focus on %1").arg(where);
    } else if (context == QLatin1StringView("WidgetWithChildrenShortcut")) {
        facts << QStringLiteral("only with the focus in %1").arg(where);
    } else {
        facts << QStringLiteral("in the window of %1").arg(where);
    }
    return facts.join(QStringLiteral("; "));
}

/// @brief factsText() for a program.
QJsonObject factsJson(const QObject *shortcut)
{
    QJsonArray places;
    for (const QObject *place : placesOf(shortcut))
        places.append(idFor(place));
    QJsonObject json{ { QStringLiteral("object"), idFor(shortcut) },
                      { QStringLiteral("enabled"), shortcut->property("enabled").toBool() },
                      { QStringLiteral("addedTo"), places } };
    if (const QString context = contextOf(shortcut); !context.isEmpty())
        json.insert(QStringLiteral("context"), context);
    return json;
}

/// @brief The objects of @p match, as "a, b, c".
QString namesOf(const ShortcutMatch &match)
{
    QStringList names;
    for (const QObject *o : match.objects)
        names << nameOf(o);
    return names.join(QStringLiteral(", "));
}

/// @brief What pressing the keys of @p match in @p window would do, as a sentence.
QString outcomeText(const ShortcutMatch &match, const QWindow *window)
{
    const QString keys = match.keys.toString(QKeySequence::PortableText);
    const QObject *focus = focusNow(window);
    const QString receiver = focus ? describeBrief(focus) : QStringLiteral("the window");
    switch (match.result) {
    case ShortcutMatch::Result::Triggers:
        return QStringLiteral("%1 would trigger %2.").arg(keys, namesOf(match));
    case ShortcutMatch::Result::Ambiguous:
        return QStringLiteral("%1 is ambiguous and would trigger nothing: %2 all match now.")
                .arg(keys, namesOf(match));
    case ShortcutMatch::Result::Kept:
        return QStringLiteral("%1 would trigger nothing: %2 takes it as a key of its own.")
                .arg(keys, receiver);
    case ShortcutMatch::Result::Begins:
        return QStringLiteral("%1 would trigger nothing yet: it begins a longer shortcut.")
                .arg(keys);
    case ShortcutMatch::Result::Ends:
        return QStringLiteral("%1 would trigger nothing: its last key ends a longer shortcut that "
                              "the others began, and is lost.")
                .arg(keys);
    case ShortcutMatch::Result::None:
        break;
    }
    return QStringLiteral("%1 would trigger nothing: no shortcut matches now, and the key goes to "
                          "%2.")
            .arg(keys, receiver);
}

/// @brief ShortcutMatch::Result for a program.
QString outcomeName(ShortcutMatch::Result result)
{
    switch (result) {
    case ShortcutMatch::Result::Triggers:
        return QStringLiteral("triggers");
    case ShortcutMatch::Result::Ambiguous:
        return QStringLiteral("ambiguous");
    case ShortcutMatch::Result::Kept:
        return QStringLiteral("kept");
    case ShortcutMatch::Result::Begins:
        return QStringLiteral("begins");
    case ShortcutMatch::Result::Ends:
        return QStringLiteral("ends");
    case ShortcutMatch::Result::None:
        break;
    }
    return QStringLiteral("none");
}

} // namespace

ShortcutMatch Input::matchShortcut(QWindow *window, const QKeySequence &keys)
{
    using Result = ShortcutMatch::Result;
    const QList<QKeyCombination> all = combinationsOf(keys);
    ShortcutMatch match;
    match.keys = keys;
    if (all.isEmpty())
        return match;
    const Injecting injecting;
    ShortcutTaker taker;
    // A key that no shortcut has: it ends a chord begun and not finished, so that the next real
    // key isn't its continuation, and puts back the modifiers that Qt remembers from the last.
    const auto end = [&taker, held = QGuiApplication::keyboardModifiers()] {
        return taker.offer(QKeyCombination(held, Qt::Key_F35));
    };
    const auto ending = qScopeGuard(end);
    if (isKeptByFocus(window, all.constFirst())) {
        match.keys = QKeySequence(all.constFirst());
        match.result = Result::Kept;
        return match;
    }
    QList<QKeyCombination> offered;
    for (const QKeyCombination k : all) {
        offered << k;
        const bool used = taker.offer(k);
        if (taker.taken || !used)
            break; // a shortcut's last key, or no shortcut's
    }
    if (offered.size() < all.size()) {
        // What these do may change what the keys after them would.
        match.keys =
                QKeySequence(offered.value(0), offered.value(1, QKeyCombination::fromCombined(0)),
                             offered.value(2, QKeyCombination::fromCombined(0)));
    }
    if (const auto first = taker.taken) {
        match.result = first->ambiguous ? Result::Ambiguous : Result::Triggers;
        match.objects =
                first->ambiguous ? clashing(taker, offered, *first) : QObjectList{ first->owner };
        return match;
    }
    if (end()) {
        match.result = Result::Begins;
    } else if (offered.size() > 1) {
        match.result = Result::Ends;
    }
    return match;
}

ToolResult Input::dryRunResult(QWindow *window, const QKeySequence &keys, const QString &note)
{
    const ShortcutMatch match = matchShortcut(window, keys);
    QString text = outcomeText(match, window) + QStringLiteral(" Nothing was pressed.");
    if (match.keys != keys) {
        text += QStringLiteral(" The keys after it weren't tried: what it does may change what "
                               "they do.");
    }
    QObjectList others = objectsWithShortcut(match.keys);
    others.removeIf([&match](const QObject *o) { return match.objects.contains(o); });
    QJsonArray objects;
    for (const QObject *o : match.objects)
        objects.append(idFor(o));
    QJsonArray notNow;
    for (const QObject *o : others.first(std::min(others.size(), kMaxOthers))) {
        text += (notNow.isEmpty() ? QStringLiteral("\nNot now: ") : QStringLiteral("\n         "))
                + QStringLiteral("%1 (%2)").arg(nameOf(o), factsText(o));
        notNow.append(factsJson(o));
    }
    if (others.size() > kMaxOthers)
        text += QStringLiteral("\n         and %1 more").arg(others.size() - kMaxOthers);
    return ToolResult::structured(
                   { { QStringLiteral("dryRun"), true },
                     { QStringLiteral("keys"), match.keys.toString(QKeySequence::PortableText) },
                     { QStringLiteral("result"), outcomeName(match.result) },
                     { QStringLiteral("objects"), objects },
                     { QStringLiteral("others"), notNow } })
            .setMessage(text + note);
}

QJsonObject Input::nameClashes(DeliveryRecorder &recorder, QWindow *window)
{
    const auto clash = recorder.ambiguousShortcut();
    if (!clash)
        return { };
    QObjectList objects;
    if (window) {
        const ShortcutMatch match = matchShortcut(window, *clash);
        // The application may have changed since: then only the one that got the event is known.
        if (match.result == ShortcutMatch::Result::Ambiguous)
            objects = match.objects;
    }
    recorder.setClashing(objects);
    QJsonArray ids;
    for (const QObject *o : std::as_const(objects))
        ids.append(idFor(o));
    return { { QStringLiteral("ambiguousShortcut"),
               QJsonObject{ { QStringLiteral("keys"), clash->toString(QKeySequence::PortableText) },
                            { QStringLiteral("objects"), ids } } } };
}

} // namespace Sonde
