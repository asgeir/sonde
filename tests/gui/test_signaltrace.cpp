// Signal traces in QML (designs 0086 and 0095): what QML does for a signal is inside it;
// and the slots a signal ran (design 0103), with a dialog's exec() inside one.

#include "guifixture.h"
#include "signalspy_p.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QTimer>
#include <QtQml/QQmlComponent>
#include <QtWidgets/QDialog>
#include <QtQuick/QQuickItem>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A set of signal-spy callbacks that does nothing, for "another tool".
Detail::SignalSpyCallbacks *otherTool()
{
    static Detail::SignalSpyCallbacks set{ [](QObject *, int, void **) { }, nullptr,
                                           [](QObject *, int) { }, nullptr };
    return &set;
}

/// @brief QML's call as Sonde wrapped it, for a tool that wraps it in turn.
Detail::DeclarativeSignalEmitted &wrappedBefore()
{
    static Detail::DeclarativeSignalEmitted call = nullptr;
    return call;
}

/// @brief Another tool's function in QtCore's call into QML, which calls the one it found.
// QtCore's DeclarativeSignalEmitted: its parameters can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void otherToolsCall(QAbstractDeclarativeData *data, QObject *sender, int signalIndex, void **argv)
{
    wrappedBefore()(data, sender, signalIndex, argv);
}

} // namespace

/// @brief Traces of an item made from QML, as text.
class QmlTraceTest : public GuiTest
{
protected:
    /// @brief Creates @p qml in the window: an item called "traced".
    QObject *create(const QByteArray &qml)
    {
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nItem {\n    objectName: 'traced'\n" + qml + "}", QUrl());
        item.reset(component.create());
        if (!item) {
            ADD_FAILURE() << component.errorString().toStdString();
            return nullptr;
        }
        qobject_cast<QQuickItem *>(item.get())->setParentItem(quick->contentItem());
        return item.get();
    }

    /// @brief Traces the item while @p act runs. @return The summary's emissions, one per
    ///        line as indented, with the object left out: "#1 fired()", "  #2 ...".
    QStringList trace(const std::function<void()> &act)
    {
        const QJsonObject t = call(QStringLiteral("signal_trace_start"),
                                   { { QStringLiteral("object"), QStringLiteral("traced") } })
                                      .value(QStringLiteral("structuredContent"))
                                      .toObject();
        act();
        const QString s =
                resultText(call(QStringLiteral("signal_trace_stop"),
                                { { QStringLiteral("trace"), t.value(QStringLiteral("trace")) } }));
        order = s.contains(QStringLiteral("In the order they began")) ? QStringLiteral("began")
                                                                      : QStringLiteral("heard");
        QStringList lines;
        static const QRegularExpression emission(QStringLiteral("^  ( *)(#\\d+) \\S+ \\S+ (.*)$"));
        for (const QString &line : s.split(u'\n')) {
            const QRegularExpressionMatch m = emission.match(line);
            if (m.hasMatch())
                lines << m.captured(1) + m.captured(2) + u' ' + m.captured(3);
        }
        return lines;
    }

    std::unique_ptr<QObject> item; ///< The QML item.
    QString order; ///< The last trace's: "began" or "heard".
};

TEST_F(QmlTraceTest, WhatQmlDoesForASignalIsInsideIt)
{
    // Design 0095: QtCore runs a signal's QML handlers and bindings before the signal-spy
    // begin callback. Sonde wraps that call, so they are nested as C++ slots are, and a
    // binding's change comes after the change it follows.
    if (!Detail::declarativeSignalEmitted())
        GTEST_SKIP() << "this Qt doesn't export QAbstractDeclarativeData::signalEmitted";
    QObject *traced = create("    signal fired()\n"
                             "    signal other()\n"
                             "    signal fromCpp()\n"
                             "    property int value: 0\n"
                             "    property int twice: value * 2\n"
                             "    onFired: { value = 2; other() }\n");
    ASSERT_TRUE(traced);
    // A slot connected in C++ runs after QML's handlers, inside the same emission.
    QObject::connect(traced, SIGNAL(fired()), traced, SIGNAL(fromCpp()));
    const QStringList lines = trace([traced] { QMetaObject::invokeMethod(traced, "fired"); });
    if (order != QLatin1String("began"))
        GTEST_SKIP() << "this Qt's signal-spy callbacks aren't available";
    EXPECT_EQ(lines,
              (QStringList{ QStringLiteral("#1 fired()"), QStringLiteral("  #2 valueChanged()"),
                            QStringLiteral("    #3 twiceChanged()"), QStringLiteral("  #4 other()"),
                            QStringLiteral("  #5 fromCpp()") }));
}

TEST_F(QmlTraceTest, AHandlerThatEmitsItsOwnSignalAgainIsNestedTwice)
{
    if (!Detail::declarativeSignalEmitted())
        GTEST_SKIP() << "this Qt doesn't export QAbstractDeclarativeData::signalEmitted";
    QObject *traced = create("    signal fired(int n)\n"
                             "    onFired: (n) => { if (n > 0) fired(n - 1) }\n");
    ASSERT_TRUE(traced);
    const QStringList lines = trace([traced] {
        QMetaObject::invokeMethod(traced, "fired", Q_ARG(int, 2));
        QMetaObject::invokeMethod(traced, "fired", Q_ARG(int, 0)); // and after them, alone
    });
    if (order != QLatin1String("began"))
        GTEST_SKIP() << "this Qt's signal-spy callbacks aren't available";
    EXPECT_EQ(lines,
              (QStringList{ QStringLiteral("#1 fired(2)"), QStringLiteral("  #2 fired(1)"),
                            QStringLiteral("    #3 fired(0)"), QStringLiteral("#4 fired(0)") }));
}

TEST_F(QmlTraceTest, ATraceThatUsesConnectionsIsInTheOrderHeard)
{
    // Another tool holds the signal-spy callbacks, so the trace uses connections, and the
    // wrapper begins nothing: what QML did comes first, flat (0086, section 3).
    auto *installed = Detail::signalSpyCallbackSet();
    if (!installed)
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    // Over what is there: nothing, or the set Sonde leaves after a trace.
    Detail::SignalSpyCallbacks *const before = installed->exchange(otherTool());
    QObject *traced = create("    signal fired()\n"
                             "    property int value: 0\n"
                             "    onFired: value = 2\n");
    ASSERT_TRUE(traced);
    const QStringList lines = trace([traced] { QMetaObject::invokeMethod(traced, "fired"); });
    Detail::SignalSpyCallbacks *ours = otherTool();
    EXPECT_TRUE(installed->compare_exchange_strong(ours, before));
    EXPECT_EQ(order, QStringLiteral("heard"));
    EXPECT_EQ(lines, QStringList()) << "a trace in the order heard lists no emissions";
}

TEST_F(QmlTraceTest, AnotherToolsFunctionInTheCallIntoQmlIsLeftAlone)
{
    // Another tool wrapped QtCore's call into QML after Sonde did, and calls Sonde's
    // wrapper in turn. Sonde doesn't wrap it again, which would call itself for ever, and
    // the order is still right through it.
    Detail::DeclarativeSignalEmitted *call = Detail::declarativeSignalEmitted();
    if (!call)
        GTEST_SKIP() << "this Qt doesn't export QAbstractDeclarativeData::signalEmitted";
    QObject *traced = create("    signal fired()\n"
                             "    property int value: 0\n"
                             "    onFired: value = 2\n");
    ASSERT_TRUE(traced);
    trace([] { }); // Sonde wraps QML's call
    wrappedBefore() = *call;
    *call = &otherToolsCall;
    const QStringList lines = trace([traced] { QMetaObject::invokeMethod(traced, "fired"); });
    EXPECT_EQ(*call, &otherToolsCall);
    *call = wrappedBefore();
    if (order != QLatin1String("began"))
        GTEST_SKIP() << "this Qt's signal-spy callbacks aren't available";
    EXPECT_EQ(lines,
              (QStringList{ QStringLiteral("#1 fired()"), QStringLiteral("  #2 valueChanged()") }));
}

TEST_F(QmlTraceTest, ATraceThatEndsInsideAQmlHandlerLeavesQtACallbackSet)
{
    // Qt loads its signal-spy callback set again after QtCore's call into QML, and uses it
    // without checking it for null. A trace that ends inside a QML handler (here in a C++
    // slot of a signal the handler emits; in an application, during a dialog's exec() run
    // from one) must leave Qt a set to load, or Qt crashes when the handler returns.
    const auto *installed = Detail::signalSpyCallbackSet();
    if (!installed)
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    QObject *traced = create("    signal fired()\n"
                             "    onFired: objectName = 'stopping'\n");
    ASSERT_TRUE(traced);
    const QJsonObject t = call(QStringLiteral("signal_trace_start"),
                               { { QStringLiteral("object"), QStringLiteral("traced") } })
                                  .value(QStringLiteral("structuredContent"))
                                  .toObject();
    if (installed->load() == nullptr)
        GTEST_SKIP() << "the trace didn't take Qt's signal-spy callbacks";
    bool stopped = false;
    QObject::connect(traced, &QObject::objectNameChanged, traced, [&] {
        stopped = true;
        call(QStringLiteral("signal_trace_stop"),
             { { QStringLiteral("trace"), t.value(QStringLiteral("trace")) } });
    });
    QMetaObject::invokeMethod(traced, "fired"); // crashed here when the set went back to null
    EXPECT_TRUE(stopped);
    const Detail::SignalSpyCallbacks *left = installed->load();
    ASSERT_NE(left, nullptr) << "Qt was left no set to load";
    EXPECT_EQ(left->signalBegin, nullptr);
    EXPECT_EQ(left->signalEnd, nullptr);
}

// --- Slots (design 0103) ------------------------------------------------------------

namespace {

/// @brief What happens around a queued slot that calls deleteLater() on its receiver and
///        then runs a dialog with exec(), as a list of steps. While the dialog runs, a
///        timer emits @p unrelated's objectNameChanged(), which a trace must not follow.
QStringList dialogSteps(QPushButton *button, QWidget *parent, QObject *unrelated)
{
    QStringList steps;
    auto *receiver = new QObject;
    QObject::connect(receiver, &QObject::destroyed, [&steps] { steps << "destroyed"; });
    const QMetaObject::Connection c = QObject::connect(
            button, &QPushButton::clicked, receiver,
            [receiver, parent, unrelated, &steps] {
                steps << "slot begins";
                receiver->deleteLater();
                QDialog dialog(parent);
                QTimer::singleShot(0, unrelated, [unrelated] {
                    unrelated->setObjectName(unrelated->objectName() + u'+');
                });
                QTimer::singleShot(10, &dialog, &QDialog::accept);
                steps << QStringLiteral("dialog returned %1").arg(dialog.exec());
                steps << "slot ends";
            },
            Qt::QueuedConnection);
    button->click();
    steps << "clicked";
    waitUntil([&steps] { return steps.contains(QStringLiteral("destroyed")); });
    steps << "after";
    QObject::disconnect(c);
    return steps;
}

} // namespace

TEST_F(GuiTest, ASlotThatRunsADialogBehavesAsWithoutATraceAndIsntFollowedInto)
{
    if (!Detail::signalSpyCallbackSet())
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    QObject unrelated;
    unrelated.setObjectName(QStringLiteral("unrelated"));
    const QObject relay; // connected, so the trace would follow it if it were inside the slot
    QObject::connect(&unrelated, &QObject::objectNameChanged, &relay, [] { }, Qt::QueuedConnection);
    const QStringList without = dialogSteps(button, form.get(), &unrelated);
    const QJsonObject t = call(QStringLiteral("signal_trace_start"),
                               { { QStringLiteral("object"), QStringLiteral("button") },
                                 { QStringLiteral("slots"), true } })
                                  .value(QStringLiteral("structuredContent"))
                                  .toObject();
    ASSERT_TRUE(
            t.value(QStringLiteral("slots")).toObject().value(QStringLiteral("recorded")).toBool());
    const QStringList with = dialogSteps(button, form.get(), &unrelated);
    const QJsonObject stopped =
            call(QStringLiteral("signal_trace_stop"),
                 { { QStringLiteral("trace"), t.value(QStringLiteral("trace")) } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    EXPECT_EQ(with, without);
    EXPECT_EQ(with.constFirst(), QStringLiteral("clicked"));
    // What the slot did itself, such as showing the dialog, is followed; what the dialog's
    // event loop ran for others is not.
    QStringList followed;
    for (const auto &row : stopped.value(QStringLiteral("signals")).toArray()) {
        followed << row.toObject().value(QStringLiteral("description")).toString() + u' '
                        + row.toObject().value(QStringLiteral("signal")).toString();
    }
    EXPECT_FALSE(followed.join(u'\n').contains(QStringLiteral("unrelated")))
            << followed.join(u'\n').toStdString();
    EXPECT_TRUE(followed.join(u'\n').contains(QStringLiteral("QDialog")))
            << followed.join(u'\n').toStdString();
    bool queued = false;
    for (const auto &row : stopped.value(QStringLiteral("slots")).toArray()) {
        queued = queued
                || row.toObject().value(QStringLiteral("connection")) == QStringLiteral("queued");
    }
    EXPECT_TRUE(queued) << QJsonDocument(stopped).toJson().toStdString();
}

TEST_F(QmlTraceTest, QmlHandlersAreOneDeliveryAndMakeTheCountAnUpperBound)
{
    // Design 0103, sections 6 and 8: what QML ran for a signal is one delivery, "qml", and
    // the count of what wasn't seen is "at most", since one handler may be several.
    if (!Detail::declarativeSignalEmitted() || !Detail::signalSpyCallbackSet())
        GTEST_SKIP() << "this Qt doesn't export what the trace needs";
    QObject *traced = create("    signal fired()\n"
                             "    property int value: 0\n"
                             "    onFired: value = 2\n");
    ASSERT_TRUE(traced);
    QTimer receiver;
    QObject::connect(traced, SIGNAL(fired()), &receiver, SLOT(stop()), Qt::QueuedConnection);
    QObject::connect(traced, SIGNAL(fired()), &receiver, SLOT(stop()));
    const QJsonObject t = call(QStringLiteral("signal_trace_start"),
                               { { QStringLiteral("object"), QStringLiteral("traced") },
                                 { QStringLiteral("slots"), true } })
                                  .value(QStringLiteral("structuredContent"))
                                  .toObject();
    QMetaObject::invokeMethod(traced, "fired");
    const QJsonObject stopped =
            call(QStringLiteral("signal_trace_stop"),
                 { { QStringLiteral("trace"), t.value(QStringLiteral("trace")) } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    QJsonObject fired;
    for (const auto &row : stopped.value(QStringLiteral("signals")).toArray()) {
        if (row.toObject().value(QStringLiteral("signal")) == QStringLiteral("fired()"))
            fired = row.toObject();
    }
    ASSERT_FALSE(fired.isEmpty()) << QJsonDocument(stopped).toJson().toStdString();
    EXPECT_TRUE(fired.value(QStringLiteral("atMost")).toBool())
            << QJsonDocument(fired).toJson().toStdString();
    QStringList connections;
    for (const auto &row : stopped.value(QStringLiteral("slots")).toArray())
        connections << row.toObject().value(QStringLiteral("connection")).toString();
    connections.sort();
    // The queued stop() ran while the client waited for signal_trace_stop's reply.
    EXPECT_EQ(connections,
              (QStringList{ QStringLiteral("direct"), QStringLiteral("qml"),
                            QStringLiteral("queued") }))
            << QJsonDocument(stopped).toJson().toStdString();
}
