/// @file focuseventsource.cpp
/// @brief The `focus` event source (design 0053).

#include "focuseventsource_p.h"
#include "eventfilters_p.h"

#include "eventsource_p.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaEnum>
#include <QtCore/QTimer>
#include <QtGui/QFocusEvent>
#include <QtGui/QGuiApplication>

#include <utility>

namespace Sonde {

namespace {

/// @brief Every focus source, for Gui::focusMayHaveChanged().
QList<QPointer<FocusEventSource>> &sources()
{
    static QList<QPointer<FocusEventSource>> list;
    return list;
}

/// @brief @p reason's name: "MouseFocusReason".
QString reasonName(Qt::FocusReason reason)
{
    return QString::fromLatin1(QMetaEnum::fromType<Qt::FocusReason>().valueToKey(reason));
}

/// @brief The focus chain, described, deepest first.
QStringList describedChain()
{
    QStringList out;
    const QList<FocusStep> chain = Gui::focusChain();
    for (auto it = chain.crbegin(); it != chain.crend(); ++it)
        out << ObjectTree::describeBrief(it->object) + QStringLiteral(" (") + it->how + u')';
    return out;
}

/// @brief The schema of the events' data, as check() makes it.
QJsonObject dataSchema()
{
    QStringList reasons;
    const QMetaEnum e = QMetaEnum::fromType<Qt::FocusReason>();
    for (int i = 0; i < e.keyCount(); ++i)
        reasons << QString::fromLatin1(e.key(i));
    const QJsonObject chain = Schema::property(JsonType::String, { });
    QJsonObject properties{
        { QStringLiteral("to"),
          Schema::arrayProperty(chain,
                                QStringLiteral("Where focus is now, deepest first, each "
                                               "with how it holds focus; empty: nowhere.")) },
        { QStringLiteral("from"),
          Schema::arrayProperty(chain, QStringLiteral("Where it was, as 'to'.")) },
        { QStringLiteral("reason"),
          Schema::enumProperty(reasons, QStringLiteral("Why it moved, as Qt says.")) }
    };
    const QJsonObject stack = Detail::eventStackProperties();
    for (auto it = stack.begin(); it != stack.end(); ++it)
        properties.insert(it.key(), it.value());
    return Detail::closedObject(
            properties, { QStringLiteral("to"), QStringLiteral("from"), QStringLiteral("reason") });
}

} // namespace

FocusEventSource::FocusEventSource(QObject *parent)
    : EventSource(QStringLiteral("focus"), QStringLiteral("where keyboard focus goes, and why"),
                  parent)
{
    Detail::setEventDataSchema(this, dataSchema());
    sources().append(this);
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        Detail::installSondesEventFilter(app, this);
        connect(app, &QGuiApplication::focusObjectChanged, this,
                [this] { mayHaveChanged(m_reason); });
        connect(app, &QGuiApplication::focusWindowChanged, this,
                [this] { mayHaveChanged(Qt::ActiveWindowFocusReason); });
    }
    // Where focus is now is the starting point, not a change.
    const QList<FocusStep> chain = Gui::focusChain();
    m_last = chain.isEmpty() ? nullptr : chain.last().object;
    m_lastChain = describedChain();
}

bool FocusEventSource::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
        // The last event says where focus ended up, so its stack is the one that counts: a
        // handler that moves focus on does so inside the event that brought it.
        // Qt also tells the style, once a handler has returned; nothing moved then.
        if (watched->isWidgetType() || watched->isWindowType() || watched->isQuickItemType())
            takeStack(SONDE_RETURN_ADDRESS(), watched);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type() was checked
        mayHaveChanged(static_cast<const QFocusEvent *>(event)->reason());
    }
    return false;
}

void FocusEventSource::takeStack(const void *below, const QObject *object)
{
    if (Detail::stacksWanted(this)->load())
        m_stack = Detail::EventStack::take(below, object);
}

void FocusEventSource::mayHaveChanged(Qt::FocusReason reason)
{
    m_reason = reason;
    // Heard of without a focus event: from Qt's signals, or a scene's focus item.
    if (!m_stack)
        takeStack(SONDE_RETURN_ADDRESS(), nullptr);
    if (m_scheduled)
        return;
    m_scheduled = true;
    // Once the application has handled the change, so the chain is where it settled.
    QTimer::singleShot(0, this, &FocusEventSource::check);
}

void FocusEventSource::check()
{
    m_scheduled = false;
    const auto stack = std::exchange(m_stack, std::nullopt);
    const QList<FocusStep> chain = Gui::focusChain();
    QObject *now = chain.isEmpty() ? nullptr : chain.last().object;
    if (now == m_last.data() && (now || m_lastChain.isEmpty()))
        return;
    const QStringList described = describedChain();
    const QString to = now ? ObjectTree::describe(now) : QStringLiteral("none");
    const QString from = m_lastChain.isEmpty() ? QStringLiteral("none") : m_lastChain.first();
    Detail::emitWithStack(
            this, LogLevel::Info,
            QStringLiteral("%1 (%2), from %3").arg(to, reasonName(m_reason), from), { },
            QJsonObject{ { QStringLiteral("to"), QJsonArray::fromStringList(described) },
                         { QStringLiteral("from"), QJsonArray::fromStringList(m_lastChain) },
                         { QStringLiteral("reason"), reasonName(m_reason) } },
            stack);
    m_last = now;
    m_lastChain = described;
    m_reason = Qt::OtherFocusReason;
}

void Gui::focusMayHaveChanged(Qt::FocusReason reason)
{
    for (const auto &source : std::as_const(sources())) {
        if (source)
            source->mayHaveChanged(reason);
    }
}

} // namespace Sonde
