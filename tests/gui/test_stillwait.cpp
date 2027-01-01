// state_wait's "still" (design 0179): it waits until input sent from elsewhere has settled,
// by the input tools' rule, and says what arrived and which object it went to.

#include "guifixture.h"

#include <sonde/objecttree.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QTimer>
#include <QtTest/QTest>
#include <QtGui/QAction>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The widgets form alone.
class StillWait : public GuiTest
{
protected:
    /// @brief No QML window: the input goes to the form.
    bool withQuick() const override { return false; }

    /// @brief state_wait with "still" and @p settleMs (and @p timeoutMs, if given).
    QJsonObject still(int settleMs, int timeoutMs = -1)
    {
        QJsonObject args{ { QStringLiteral("still"), true },
                          { QStringLiteral("settleMs"), settleMs } };
        if (timeoutMs >= 0)
            args.insert(QStringLiteral("timeoutMs"), timeoutMs);
        return call(QStringLiteral("state_wait"), args);
    }
};

/// @brief @p r's structured content.
QJsonObject fieldsOf(const QJsonObject &r)
{
    return r.value(QStringLiteral("structuredContent")).toObject();
}

} // namespace

TEST_F(StillWait, NamesInputFromElsewhereAndSettlesAfterTheLast)
{
    // Keys sent to the window as the platform sends them, 50 ms after the call: they start
    // the settle again, so the reply comes no sooner than settleMs after them. The last key
    // starts it again while it is delivered, inside keyClick(): sentAtMs is taken before
    // that, as after it the clock has run on by however long delivery took (2 ms more
    // than the settle under TSan).
    constexpr int kSettle = 100;
    QElapsedTimer whole;
    whole.start();
    qint64 sentAtMs = -1;
    QTimer::singleShot(50, form.get(), [this, &whole, &sentAtMs] {
        QTest::keyClick(form->windowHandle(), Qt::Key_K);
        sentAtMs = whole.elapsed();
        QTest::keyClick(form->windowHandle(), Qt::Key_A, Qt::ControlModifier);
    });
    const QJsonObject r = still(kSettle);
    const qint64 wholeMs = whole.elapsed();
    const QString said = resultText(r);
    ASSERT_GE(sentAtMs, 0) << said.toStdString();
    EXPECT_GE(wholeMs, sentAtMs + kSettle) << said.toStdString();
    EXPECT_TRUE(said.startsWith(QStringLiteral("Still after "))) << said.toStdString();
    EXPECT_TRUE(said.contains(QStringLiteral("Received:\n  text \"k\", key Ctrl+A: ")
                              + ObjectTree::describeBrief(edit)))
            << said.toStdString();
    const QJsonObject fields = fieldsOf(r);
    EXPECT_TRUE(fields.value(QStringLiteral("met")).toBool()) << said.toStdString();
    const QJsonArray received = fields.value(QStringLiteral("received")).toArray();
    ASSERT_EQ(received.size(), 1) << said.toStdString();
    EXPECT_EQ(received.at(0).toObject().value(QStringLiteral("object")).toString(),
              ObjectTree::idFor(edit));
    EXPECT_EQ(edit->text(), QStringLiteral("k"));
}

TEST_F(StillWait, NamesAKeyAShortcutTook)
{
    // Qt tries shortcuts before a window sees the key, so Ctrl+F reaches the action, not the
    // window: the wait still counts it, and names the action it went to.
    QAction find(QStringLiteral("Find"), form.get());
    find.setObjectName(QStringLiteral("findAction"));
    find.setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    form->addAction(&find);
    int triggered = 0;
    QObject::connect(&find, &QAction::triggered, form.get(), [&triggered] { ++triggered; });
    QTimer::singleShot(50, form.get(), [this] {
        QTest::keyClick(form->windowHandle(), Qt::Key_F, Qt::ControlModifier);
    });
    const QJsonObject r = still(100);
    const QString said = resultText(r);
    EXPECT_EQ(triggered, 1) << said.toStdString();
    EXPECT_TRUE(said.startsWith(QStringLiteral("Still after "))) << said.toStdString();
    EXPECT_TRUE(said.contains(QStringLiteral("Received:\n  key Ctrl+F: ")
                              + ObjectTree::describeBrief(&find)))
            << said.toStdString();
    form->removeAction(&find);
}

TEST_F(StillWait, SaysWhenNoInputArrived)
{
    constexpr int kSettle = 80;
    QElapsedTimer whole;
    whole.start();
    const QJsonObject r = still(kSettle);
    EXPECT_GE(whole.elapsed(), kSettle) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("No input arrived; still after ")))
            << resultText(r).toStdString();
    EXPECT_TRUE(fieldsOf(r).value(QStringLiteral("received")).toArray().isEmpty());
    EXPECT_GE(fieldsOf(r).value(QStringLiteral("waitedMs")).toInt(), kSettle);
}

TEST_F(StillWait, InputThatKeepsArrivingIsNotStill)
{
    // A move every 20 ms never leaves the 100 ms of quiet: the wait ends at its timeout.
    int step = 0;
    QTimer mover;
    QObject::connect(&mover, &QTimer::timeout, form.get(), [this, &step] {
        QTest::mouseMove(form->windowHandle(), QPoint(20 + (step++ % 50), 20));
    });
    mover.start(20);
    const QJsonObject r = still(100, 400);
    mover.stop();
    EXPECT_FALSE(fieldsOf(r).value(QStringLiteral("met")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("input kept arriving")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("move ×"))) << resultText(r).toStdString();
}
