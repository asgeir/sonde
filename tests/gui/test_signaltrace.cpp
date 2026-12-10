// Signal traces in QML (designs 0086 and 0095): what QML does for a signal is inside it.

#include "guifixture.h"
#include "signalspy_p.h"

#include <QtQml/QQmlComponent>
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
