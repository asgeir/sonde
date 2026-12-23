// The code behind an event (design 0150): focus changes and watched signals say which function
// of the application's caused them, and event_read gives the whole stack.

#include "guifixture.h"
#include "stackcapture_p.h"

#include <sonde/eventsource.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QScopeGuard>
#include <QtCore/QThread>
#include <QtGui/QFocusEvent>
#include <QtQml/QQmlContext>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

using namespace Sonde;
using namespace SondeTest;

#if defined(_MSC_VER)
#  define SONDE_TEST_NOINLINE __declspec(noinline)
#else
#  define SONDE_TEST_NOINLINE __attribute__((noinline))
#endif

namespace {

/// @brief Keeps a call from being the last thing a function does, where it could be a jump.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile int g_after = 0;

/// @brief Moves focus to @p widget: not exported, as an application's own functions aren't.
SONDE_TEST_NOINLINE void stealFocus(QWidget *widget)
{
    widget->setFocus();
    g_after = g_after + 1;
}

/// @brief Clicks @p target.
SONDE_TEST_NOINLINE void pressForTheUser(QPushButton *target)
{
    target->click();
    g_after = g_after + 1;
}

/// @brief A widget that hands focus on as soon as it gets it.
class Relay : public QLineEdit
{
public:
    /// @brief Hands focus on to @p next.
    explicit Relay(QWidget *next) : m_next(next) { }

protected:
    /// @brief Hands it on.
    void focusInEvent(QFocusEvent *event) override
    {
        QLineEdit::focusInEvent(event);
        stealFocus(m_next);
        g_after = g_after + 1;
    }

private:
    QWidget *m_next; ///< Who gets it.
};

/// @brief Emits a signal of its own from a function of its own, and lets QML call C++.
class Emitter : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

    /// @brief Emits changed().
    SONDE_TEST_NOINLINE void change()
    {
        Q_EMIT changed(1);
        g_after = g_after + 1;
    }
    /// @brief Emits changed(), called from QML.
    Q_INVOKABLE void changeFromQml() { change(); }
    /// @brief Throws a JavaScript error, and emits changed() while it is on its way.
    Q_INVOKABLE void throwAndChange()
    {
        qmlEngine->throwError(QStringLiteral("on purpose"));
        change();
    }

    QJSEngine *qmlEngine = nullptr; ///< For throwAndChange().

Q_SIGNALS:
    /// @brief Something changed.
    void
    changed(int value); // NOLINT(readability-inconsistent-declaration-parameter-name): moc names it
};

/// @brief Emits changed() as it is destroyed.
class LastWords : public Emitter
{
public:
    using Emitter::Emitter;
    Q_DISABLE_COPY_MOVE(LastWords)
    /// @brief Emits it.
    ~LastWords() override { change(); }
};

/// @brief The fixture, with event_read's events at hand.
class EventStacksTest : public GuiTest
{
protected:
    /// @brief Where the log is now.
    qint64 now()
    {
        return data(call(QStringLiteral("event_read"), { { QStringLiteral("limit"), 0 } }))
                .value(QStringLiteral("lastSequence"))
                .toInteger();
    }
    /// @brief The events of @p source after @p since, once there is one; with their stacks if
    ///        @p stacks.
    QJsonArray eventsAfter(qint64 since, const QString &source, bool stacks = false)
    {
        QJsonArray events;
        waitUntil([&] {
            events = data(call(QStringLiteral("event_read"),
                               { { QStringLiteral("sources"), QJsonArray{ source } },
                                 { QStringLiteral("sinceSequence"), since },
                                 { QStringLiteral("stacks"), stacks } }))
                             .value(QStringLiteral("events"))
                             .toArray();
            return !events.isEmpty();
        });
        return events;
    }
    /// @brief The last focus event after @p since.
    QJsonObject focusAfter(qint64 since, bool stacks = false)
    {
        return eventsAfter(since, QStringLiteral("focus"), stacks).last().toObject();
    }
    /// @brief `by` of @p event.
    static QJsonObject by(const QJsonObject &event)
    {
        return event.value(QStringLiteral("data"))
                .toObject()
                .value(QStringLiteral("by"))
                .toObject();
    }
    /// @brief The function in `by` of @p event.
    static QString function(const QJsonObject &event)
    {
        return by(event).value(QStringLiteral("function")).toString();
    }
    /// @brief The frames of @p event read with its stack.
    static QJsonArray frames(const QJsonObject &event)
    {
        return event.value(QStringLiteral("data"))
                .toObject()
                .value(QStringLiteral("samples"))
                .toArray()
                .first()
                .toObject()
                .value(QStringLiteral("frames"))
                .toArray();
    }
    /// @brief Whether `by` of @p event is @p name's function: on Windows, names have no
    ///        parameters.
    static bool isBy(const QJsonObject &event, QLatin1StringView name)
    {
        return function(event).section(u'(', 0, -2).endsWith(name)
                || function(event).endsWith(name);
    }
    /// @brief @p event as text, for a failure's message: its `by`, and its own message, which
    ///        has the stack if it was asked for.
    static std::string shown(const QJsonObject &event)
    {
        return QJsonDocument(by(event)).toJson(QJsonDocument::Compact).toStdString() + "\n"
                + event.value(QStringLiteral("message")).toString().toStdString();
    }
    /// @brief Watches @p signal of @p object.
    void watch(const QString &object, const QString &signal)
    {
        ASSERT_FALSE(fails(
                QStringLiteral("signal_watch"),
                { { QStringLiteral("object"), object }, { QStringLiteral("signal"), signal } }));
    }

private:
    /// @brief The structured data of @p result.
    static QJsonObject data(const QJsonObject &result)
    {
        return result.value(QStringLiteral("structuredContent")).toObject();
    }
};

/// @brief The same without the QML window.
class EventStacksWidgetsTest : public EventStacksTest
{
protected:
    bool withQuick() const override { return false; }
};

} // namespace

TEST_F(EventStacksWidgetsTest, AFocusEventNamesTheFunctionThatMovedIt)
{
    const qint64 since = now();
    QObject::connect(button, &QPushButton::clicked, check, [this] { stealFocus(check); });
    button->click();
    const QJsonObject event = focusAfter(since);
    // In an anonymous namespace: on Linux only the file's own symbol table has it.
    EXPECT_TRUE(function(event).contains(QStringLiteral("stealFocus"))) << shown(event);
    EXPECT_FALSE(by(event).value(QStringLiteral("module")).toString().isEmpty()) << shown(event);
    const QString message = event.value(QStringLiteral("message")).toString();
    EXPECT_TRUE(message.contains(QStringLiteral("; by "))) << shown(event);
    // The whole stack only when asked for.
    const QJsonObject data = event.value(QStringLiteral("data")).toObject();
    EXPECT_FALSE(data.contains(QStringLiteral("samples"))) << shown(event);
    EXPECT_FALSE(message.contains(u'\n')) << shown(event);
}

TEST_F(EventStacksWidgetsTest, TheStackOfAnEventAlreadyRecordedIsReadLater)
{
    const qint64 since = now();
    stealFocus(check);
    ASSERT_FALSE(focusAfter(since).isEmpty());
    const QJsonObject event = focusAfter(since, true);
    const QJsonArray stack = frames(event);
    ASSERT_FALSE(stack.isEmpty()) << shown(event);
    EXPECT_TRUE(std::any_of(stack.begin(), stack.end(), [](const auto &frame) {
        return frame.toObject()
                .value(QStringLiteral("name"))
                .toString()
                .contains(QStringLiteral("stealFocus"));
    })) << shown(event);
    // It starts at the code that sent the event: not Sonde's, nor what delivers events.
    const QString top = stack.first().toObject().value(QStringLiteral("name")).toString();
    EXPECT_FALSE(top.contains(QStringLiteral("Sonde::"))) << shown(event);
    EXPECT_FALSE(top.contains(QStringLiteral("notify"))) << shown(event);
    // Every module it gives is one of its frames'.
    const QJsonArray modules = event.value(QStringLiteral("data"))
                                       .toObject()
                                       .value(QStringLiteral("modules"))
                                       .toArray();
    for (int i = 0; i < modules.size(); ++i) {
        EXPECT_TRUE(std::any_of(stack.begin(), stack.end(), [i](const auto &frame) {
            return frame.toObject().value(QStringLiteral("module")).toInt(-1) == i;
        })) << shown(event);
    }
    EXPECT_TRUE(event.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("; the stack:\n")))
            << shown(event);
}

TEST_F(EventStacksWidgetsTest, AClickThatMovesFocusNamesNobody)
{
    check->setFocus();
    ASSERT_TRUE(waitUntil([this] { return check->hasFocus(); }));
    QCoreApplication::processEvents();
    const qint64 since = now();
    ASSERT_FALSE(fails(QStringLiteral("input_click"),
                       { { QStringLiteral("object"), QStringLiteral("edit") } }));
    const QJsonObject event = focusAfter(since, true);
    EXPECT_TRUE(event.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("MouseFocusReason")))
            << shown(event);
    EXPECT_TRUE(by(event).isEmpty()) << shown(event);
    EXPECT_FALSE(event.value(QStringLiteral("message")).toString().contains(QStringLiteral("; by")))
            << shown(event);
}

// The code that runs an event loop, here for a while at most, is under whatever happens in it.
TEST_F(EventStacksWidgetsTest, QueuedWorkNamesNobody)
{
    const qint64 since = now();
    QMetaObject::invokeMethod(check, "setFocus", Qt::QueuedConnection);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const QJsonObject event = focusAfter(since, true);
    EXPECT_FALSE(frames(event).isEmpty()) << shown(event);
    EXPECT_TRUE(by(event).isEmpty()) << shown(event);
}

// The function that decided where focus ended up, not the one that moved it first.
TEST_F(EventStacksWidgetsTest, FocusHandedOnNamesWhoHandedItOn)
{
    auto *relay = new Relay(list);
    relay->setObjectName(QStringLiteral("relay"));
    form->layout()->addWidget(relay);
    const qint64 since = now();
    relay->setFocus();
    ASSERT_TRUE(waitUntil([this] { return list->hasFocus(); }));
    const QJsonObject event = focusAfter(since, true);
    const QJsonArray stack = frames(event);
    EXPECT_TRUE(function(event).contains(QStringLiteral("stealFocus"))) << shown(event);
    EXPECT_TRUE(std::any_of(stack.begin(), stack.end(), [](const auto &frame) {
        return frame.toObject()
                .value(QStringLiteral("name"))
                .toString()
                .contains(QStringLiteral("Relay::focusInEvent"));
    })) << shown(event);
}

TEST_F(EventStacksWidgetsTest, AWatchedSignalNamesItsEmitter)
{
    watch(QStringLiteral("button"), QStringLiteral("clicked"));
    const qint64 since = now();
    pressForTheUser(button);
    const QJsonObject event = eventsAfter(since, QStringLiteral("signals")).first().toObject();
    EXPECT_TRUE(function(event).contains(QStringLiteral("pressForTheUser"))) << shown(event);
}

// A signal's own function is in the application's module too, and emits nothing by itself.
TEST_F(EventStacksWidgetsTest, AnApplicationsOwnSignalNamesItsCaller)
{
    Emitter emitter;
    emitter.setObjectName(QStringLiteral("emitter"));
    emitter.setParent(QCoreApplication::instance());
    const auto unparent = qScopeGuard([&emitter] { emitter.setParent(nullptr); });
    watch(QStringLiteral("emitter"), QStringLiteral("changed"));
    const qint64 since = now();
    emitter.change();
    const QJsonObject event = eventsAfter(since, QStringLiteral("signals")).first().toObject();
    EXPECT_TRUE(isBy(event, QLatin1StringView("Emitter::change"))) << shown(event);
}

// The event is made on the main thread; the stack is the emitting thread's.
TEST_F(EventStacksWidgetsTest, AWorkersEmissionHasTheWorkersStack)
{
    Emitter emitter;
    emitter.setObjectName(QStringLiteral("emitter"));
    emitter.setParent(QCoreApplication::instance());
    const auto unparent = qScopeGuard([&emitter] { emitter.setParent(nullptr); });
    watch(QStringLiteral("emitter"), QStringLiteral("changed"));
    const qint64 since = now();
    const std::unique_ptr<QThread> worker(QThread::create([&emitter] { emitter.change(); }));
    worker->start();
    ASSERT_TRUE(worker->wait());
    const QJsonObject event =
            eventsAfter(since, QStringLiteral("signals"), true).first().toObject();
    EXPECT_TRUE(isBy(event, QLatin1StringView("Emitter::change"))) << shown(event);
    const QJsonArray stack = frames(event);
    EXPECT_FALSE(std::any_of(stack.begin(), stack.end(), [](const auto &frame) {
        return frame.toObject()
                .value(QStringLiteral("name"))
                .toString()
                .startsWith(QStringLiteral("main"));
    })) << shown(event);
}

// An application's own source that reacts to an event wasn't called from that event's code.
TEST_F(EventStacksWidgetsTest, AnEventMadeWhileAnotherIsDeliveredHasNoStack)
{
    auto *mine = new EventSource(QStringLiteral("mine"), QStringLiteral("a test's"), &server);
    server.addEventSource(mine);
    for (const EventSource *source : server.eventSources()) {
        if (source->name() == QLatin1StringView("focus")) {
            QObject::connect(source, &EventSource::eventOccurred, mine, [mine](const Event &) {
                mine->emitEvent(LogLevel::Info, QStringLiteral("focus moved"));
            });
        }
    }
    const qint64 since = now();
    stealFocus(check);
    ASSERT_FALSE(frames(focusAfter(since, true)).isEmpty());
    const QJsonArray events = eventsAfter(since, QStringLiteral("mine"), true);
    ASSERT_FALSE(events.isEmpty());
    EXPECT_TRUE(frames(events.first().toObject()).isEmpty()) << shown(events.first().toObject());
}

TEST_F(EventStacksWidgetsTest, TheApplicationTurnsThemOff)
{
    server.setStackSampling(StackSampling::Off);
    watch(QStringLiteral("button"), QStringLiteral("clicked"));
    const qint64 since = now();
    stealFocus(check);
    pressForTheUser(button);
    EXPECT_TRUE(by(focusAfter(since)).isEmpty());
    EXPECT_TRUE(frames(focusAfter(since, true)).isEmpty());
    EXPECT_TRUE(by(eventsAfter(since, QStringLiteral("signals")).first().toObject()).isEmpty());
    server.setStackSampling(StackSampling::DuringStalls);
    const qint64 later = now();
    stealFocus(edit);
    EXPECT_FALSE(by(focusAfter(later)).isEmpty());
}

// Naming a stack takes a hundred times what the rest does, so it is done once for each place.
TEST_F(EventStacksWidgetsTest, APlaceIsNamedOnce)
{
    Emitter emitter;
    emitter.setObjectName(QStringLiteral("emitter"));
    emitter.setParent(QCoreApplication::instance());
    const auto unparent = qScopeGuard([&emitter] { emitter.setParent(nullptr); });
    watch(QStringLiteral("emitter"), QStringLiteral("changed"));
    const auto run = [&emitter](int times) {
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < times; ++i)
            emitter.change();
        return static_cast<double>(timer.nsecsElapsed()) / times;
    };
    run(100); // names it
    // The best of a few runs, against the same without stacks: a ratio on this machine.
    double with = run(500);
    server.setStackSampling(StackSampling::Off);
    double without = run(500);
    for (int i = 0; i < 4; ++i) {
        server.setStackSampling(StackSampling::DuringStalls);
        with = std::min(with, run(500));
        server.setStackSampling(StackSampling::Off);
        without = std::min(without, run(500));
    }
    RecordProperty("ratio", QString::number(with / without, 'f', 2).toStdString());
    EXPECT_LT(with, without * 8) << with << " ns against " << without << " ns";
}

TEST_F(EventStacksTest, AQmlFunctionIsNamedWithItsLine)
{
    QQmlComponent component(&engine);
    component.setData(R"(import QtQuick
Item {
    objectName: "qmlRoot"
    signal go()
    function steal() {
        two.forceActiveFocus()
    }
    onGo: steal()
    TextInput { id: one; objectName: "one"; focus: true }
    TextInput { id: two; objectName: "two" }
})",
                      QUrl(QStringLiteral("qrc:/Stacks.qml")));
    const std::unique_ptr<QQuickItem> item(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_TRUE(item) << component.errorString().toStdString();
    item->setParentItem(quick->contentItem());
    quick->requestActivate();
    ASSERT_TRUE(waitUntil([this] { return QGuiApplication::focusWindow() == quick.get(); }));
    auto *one = item->findChild<QQuickItem *>(QStringLiteral("one"));
    // Again and again: QML's JIT compiles the functions after a few calls, and then the C++
    // stack has code of no module in it.
    for (int i = 0; i < 12; ++i) {
        one->forceActiveFocus();
        QCoreApplication::processEvents();
        const qint64 since = now();
        QMetaObject::invokeMethod(item.get(), "go");
        const QJsonObject event = focusAfter(since, true);
        ASSERT_EQ(function(event).toStdString(), "steal()") << i << ": " << shown(event);
        EXPECT_EQ(by(event).value(QStringLiteral("line")).toInt(), 6) << shown(event);
        EXPECT_TRUE(event.value(QStringLiteral("message"))
                            .toString()
                            .contains(QStringLiteral("; by steal() (Stacks.qml:6)")))
                << shown(event);
        // Both of QML's functions, where QML is on the stack, and past it who called.
        const QJsonArray stack = frames(event);
        int qml = 0;
        bool caller = false;
        for (const auto &value : stack) {
            const QJsonObject frame = value.toObject();
            qml += frame.contains(QStringLiteral("qml")) ? 1 : 0;
            caller = caller
                    || frame.value(QStringLiteral("name"))
                               .toString()
                               .contains(QStringLiteral("AQmlFunctionIsNamedWithItsLine"));
        }
        EXPECT_EQ(qml, 2) << i << ": " << shown(event);
        EXPECT_TRUE(caller) << i << ": " << shown(event);
    }
}

TEST_F(EventStacksTest, CppThatQmlCalledComesFirst)
{
    Emitter emitter;
    emitter.setObjectName(QStringLiteral("emitter"));
    emitter.setParent(QCoreApplication::instance());
    const auto unparent = qScopeGuard([&emitter] { emitter.setParent(nullptr); });
    watch(QStringLiteral("emitter"), QStringLiteral("changed"));
    const QJSValue target = engine.newQObject(&emitter);
    QQmlEngine::setObjectOwnership(&emitter, QQmlEngine::CppOwnership);
    engine.globalObject().setProperty(QStringLiteral("emitter"), target);
    const qint64 since = now();
    // The engine belongs to the fixture: it is found through its window's items.
    engine.evaluate(QStringLiteral("(function outer() { emitter.changeFromQml(); })()"),
                    QStringLiteral("script.js"));
    const QJsonObject event =
            eventsAfter(since, QStringLiteral("signals"), true).first().toObject();
    EXPECT_TRUE(isBy(event, QLatin1StringView("Emitter::change"))) << shown(event);
    const QJsonArray stack = frames(event);
    EXPECT_TRUE(std::any_of(stack.begin(), stack.end(), [](const auto &frame) {
        return frame.toObject().value(QStringLiteral("name")).toString()
                == QStringLiteral("outer()");
    })) << shown(event);
}

// Asking an engine for its stack while an exception is on its way would swallow it.
TEST_F(EventStacksTest, APendingExceptionStillReachesItsCatch)
{
    Emitter emitter;
    emitter.qmlEngine = &engine;
    emitter.setObjectName(QStringLiteral("emitter"));
    emitter.setParent(QCoreApplication::instance());
    const auto unparent = qScopeGuard([&emitter] { emitter.setParent(nullptr); });
    watch(QStringLiteral("emitter"), QStringLiteral("changed"));
    QQmlEngine::setObjectOwnership(&emitter, QQmlEngine::CppOwnership);
    engine.globalObject().setProperty(QStringLiteral("emitter"), engine.newQObject(&emitter));
    const qint64 since = now();
    const QJSValue result = engine.evaluate(
            QStringLiteral("(function() { try { emitter.throwAndChange(); return 'lost' }"
                           " catch (e) { return 'caught ' + e.message } })()"));
    EXPECT_EQ(result.toString().toStdString(), "caught on purpose");
    EXPECT_FALSE(eventsAfter(since, QStringLiteral("signals")).isEmpty());
}

// An object that JavaScript owns goes with its engine, which can't run anything any more.
TEST_F(EventStacksTest, AnEnginesLastObjectEmitsSafely)
{
    quick.reset(); // so that no other engine is found
    auto own = std::make_unique<QQmlEngine>();
    own->setParent(QCoreApplication::instance());
    auto *owned = new LastWords; // NOLINT(cppcoreguidelines-owning-memory): the engine's
    owned->setObjectName(QStringLiteral("owned"));
    own->rootContext()->setContextProperty(QStringLiteral("found"), owned);
    QQmlEngine::setContextForObject(owned, own->rootContext());
    owned->setParent(QCoreApplication::instance());
    watch(QStringLiteral("owned"), QStringLiteral("changed"));
    owned->setParent(nullptr);
    QQmlEngine::setObjectOwnership(owned, QQmlEngine::JavaScriptOwnership);
    own->globalObject().setProperty(QStringLiteral("owned"), own->newQObject(owned));
    const QPointer<QObject> gone(owned);
    const qint64 since = now();
    own.reset();
    EXPECT_TRUE(gone.isNull());
    EXPECT_FALSE(eventsAfter(since, QStringLiteral("signals"), true).isEmpty());
}

#include "test_eventstacks.moc"
