// The hand-over panel, app_handover and the handover events (design 0048).

#include "guifixture.h"

#include <QtCore/QJsonArray>
#include "handover_p.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QPointer>
#include <QtQuick/QQuickItem>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Whether @p result is a tool error.
bool isError(const QJsonObject &result)
{
    return result.value(QStringLiteral("isError")).toBool();
}

} // namespace

TEST_F(GuiTest, HandoverPanelInAWidgetsWindow)
{
    QString t = text(QStringLiteral("app_handover"),
                     { { QStringLiteral("to"), QStringLiteral("user") },
                       { QStringLiteral("message"), QStringLiteral("Try typing in the field") },
                       { QStringLiteral("window"), QStringLiteral("form") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("The user has control"))) << t.toStdString();

    const QPointer<QWidget> panel =
            form->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);
    EXPECT_TRUE(panel->isVisible());
    EXPECT_EQ(panel->findChild<QLabel *>(QStringLiteral("sondeHandoverMessage"))->text(),
              QStringLiteral("Try typing in the field"));
    auto *handBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    ASSERT_TRUE(handBack);
    EXPECT_EQ(handBack->text(), QStringLiteral("Hand to agent"));

    // Sonde's, not the application's: not in the tree, and not what object_at finds.
    t = text(QStringLiteral("object_tree"), { { QStringLiteral("root"), QStringLiteral("form") } });
    EXPECT_FALSE(t.contains(QStringLiteral("sondeHandover"))) << t.toStdString();
    const QPoint centre = panel->geometry().center();
    t = text(QStringLiteral("object_at"),
             { { QStringLiteral("window"), QStringLiteral("form") },
               { QStringLiteral("x"), centre.x() },
               { QStringLiteral("y"), centre.y() } });
    EXPECT_FALSE(t.contains(QStringLiteral("sondeHandover"))) << t.toStdString();

    // The user has control: tools that act are refused, tools that read are not.
    QJsonObject r = call(QStringLiteral("input_click"),
                         { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("The user has control: you handed it to "
                                                      "them at ")))
            << resultText(r).toStdString();
    EXPECT_EQ(buttonClicks, 0);
    EXPECT_TRUE(isError(call(QStringLiteral("object_set"),
                             { { QStringLiteral("object"), QStringLiteral("button") },
                               { QStringLiteral("property"), QStringLiteral("text") },
                               { QStringLiteral("value"), QStringLiteral("x") } })));
    EXPECT_FALSE(isError(call(QStringLiteral("app_info"))));
    // Only the user hands control back.
    r = call(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("agent") } });
    EXPECT_TRUE(isError(r));

    // The user replies and hands control to the agent.
    panel->findChild<QLineEdit *>(QStringLiteral("sondeHandoverReply"))
            ->setText(QStringLiteral("done"));
    QTest::mouseClick(handBack, Qt::LeftButton);
    t = text(QStringLiteral("event_read"),
             { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } } });
    EXPECT_TRUE(t.contains(QStringLiteral("The user handed control to the agent: \\\"done\\\"")))
            << t.toStdString();
    // While the agent works, the bottom row has no button: "Take back" is in the heading row
    // (design 0084).
    EXPECT_FALSE(handBack->isVisible());
    auto *takeBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverTakeBackButton"));
    ASSERT_TRUE(takeBack);
    EXPECT_TRUE(takeBack->isVisible());
    EXPECT_EQ(takeBack->text(), QStringLiteral("Take back"));
    EXPECT_LT(takeBack->geometry().bottom(), handBack->geometry().top());
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("button") },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(buttonClicks, 1);

    // The user takes control back.
    QTest::mouseClick(takeBack, Qt::LeftButton);
    EXPECT_FALSE(takeBack->isVisible());
    EXPECT_TRUE(handBack->isVisible());
    t = text(QStringLiteral("event_read"),
             { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } } });
    EXPECT_TRUE(t.contains(QStringLiteral("The user took control back"))) << t.toStdString();
    // The refusal says how and when, so an agent that didn't hand it over knows why.
    r = call(QStringLiteral("input_click"),
             { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_TRUE(isError(r));
    EXPECT_TRUE(resultText(r).contains(QRegularExpression(QStringLiteral(
            "they took it back at \\d\\d:\\d\\d with the hand-over panel's button"))))
            << resultText(r).toStdString();
    // Closing is the agent's, on its turn.
    EXPECT_TRUE(isError(call(QStringLiteral("app_handover"),
                             { { QStringLiteral("to"), QStringLiteral("close") } })));
    QTest::mouseClick(handBack, Qt::LeftButton);
    t = text(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("close") } });
    EXPECT_TRUE(t.contains(QStringLiteral("closed"))) << t.toStdString();
    EXPECT_FALSE(panel);
}

TEST_F(GuiTest, HandoverPanelInAQuickWindow)
{
    const QString t = text(QStringLiteral("app_handover"),
                           { { QStringLiteral("to"), QStringLiteral("question") },
                             { QStringLiteral("message"), QStringLiteral("Does it blink?") },
                             { QStringLiteral("window"), QStringLiteral("Quick Window") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("The user has control"))) << t.toStdString();

    auto *panel = quick->contentItem()->findChild<QQuickItem *>(
            QStringLiteral("sondeHandoverPanel"), Qt::FindDirectChildrenOnly);
    ASSERT_TRUE(panel);
    EXPECT_TRUE(panel->isVisible());
    EXPECT_TRUE(panel->property("usersTurn").toBool());
    EXPECT_EQ(panel->findChild<QObject *>(QStringLiteral("sondeHandoverMessage"))
                      ->property("text")
                      .toString(),
              QStringLiteral("Does it blink?"));

    const QString tree = text(QStringLiteral("object_tree"),
                              { { QStringLiteral("root"), QStringLiteral("quickWin") } });
    EXPECT_FALSE(tree.contains(QStringLiteral("sondeHandover"))) << tree.toStdString();
    // The panel's Column places its children just before a frame: until then the button is
    // elsewhere, and a press there would miss it.
    auto *handBack = panel->findChild<QQuickItem *>(QStringLiteral("sondeHandoverButton"));
    ASSERT_TRUE(handBack);
    ASSERT_TRUE(waitUntil([handBack] { return handBack->y() > 0; }));
    const QPointF centre = panel->mapToScene(QPointF(panel->width() / 2, panel->height() / 2));
    const QString at = text(QStringLiteral("object_at"),
                            { { QStringLiteral("window"), QStringLiteral("Quick Window") },
                              { QStringLiteral("x"), centre.x() },
                              { QStringLiteral("y"), centre.y() } });
    EXPECT_FALSE(at.contains(QStringLiteral("sondeHandover"))) << at.toStdString();

    // The user presses "Hand to agent".
    const QPointF press =
            handBack->mapToScene(QPointF(handBack->width() / 2, handBack->height() / 2));
    QTest::mouseClick(quick.get(), Qt::LeftButton, { }, press.toPoint());
    const QString events =
            text(QStringLiteral("event_read"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } } });
    EXPECT_TRUE(events.contains(QStringLiteral("The user handed control to the agent")))
            << events.toStdString();
    EXPECT_FALSE(panel->property("usersTurn").toBool());
}

TEST_F(GuiTest, APressRightAfterThePanelChangedIsIgnored)
{
    // Design 0084: a second click, or a double-click, lands on nothing new. The guard is
    // set long here, so how fast the machine is doesn't matter, then off again.
    text(QStringLiteral("app_handover"),
         { { QStringLiteral("to"), QStringLiteral("user") },
           { QStringLiteral("message"), QStringLiteral("Go") },
           { QStringLiteral("window"), QStringLiteral("form") } });
    const QPointer<QWidget> panel =
            form->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);
    auto *handBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    auto *takeBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverTakeBackButton"));
    ASSERT_TRUE(handBack && takeBack);

    HandoverState::setPressGuard(std::chrono::hours(1));
    QTest::mouseClick(handBack, Qt::LeftButton); // ignored: the panel just changed
    EXPECT_TRUE(handBack->isVisible());
    HandoverState::setPressGuard(std::chrono::milliseconds::zero());
    QTest::mouseClick(handBack, Qt::LeftButton); // the agent's turn now
    EXPECT_TRUE(takeBack->isVisible());

    HandoverState::setPressGuard(std::chrono::hours(1));
    QTest::mouseClick(takeBack, Qt::LeftButton); // ignored
    EXPECT_TRUE(takeBack->isVisible());
    // The agent's own calls aren't presses, and are never held back.
    const QString t = text(QStringLiteral("app_handover"),
                           { { QStringLiteral("to"), QStringLiteral("user") },
                             { QStringLiteral("message"), QStringLiteral("Again") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("The user has control"))) << t.toStdString();
    HandoverState::setPressGuard(std::chrono::milliseconds::zero());
    QTest::mouseClick(handBack, Qt::LeftButton);
    text(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("close") } });
    EXPECT_FALSE(panel);
}

TEST_F(GuiTest, APanelPressLeavesTheKeyboardWithTheApplication)
{
    // Design 0171: Qt gives the focus of a widget it hides to the next in the chain. When
    // that was "Take back", the user's next space took control back (tour run 12).
    text(QStringLiteral("app_handover"),
         { { QStringLiteral("to"), QStringLiteral("show") },
           { QStringLiteral("message"), QStringLiteral("Show me") },
           { QStringLiteral("window"), QStringLiteral("form") } });
    const QPointer<QWidget> panel =
            form->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);
    auto *handBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    auto *takeBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverTakeBackButton"));
    auto *reply = panel->findChild<QLineEdit *>(QStringLiteral("sondeHandoverReply"));
    ASSERT_TRUE(handBack && takeBack && reply);
    const auto space = [] {
        QWidget *target = QApplication::focusWidget();
        ASSERT_TRUE(target);
        QTest::keyClick(target, Qt::Key_Space);
    };

    // A click leaves the keyboard where it was, and a space then goes to the application.
    edit->setFocus(Qt::OtherFocusReason);
    QTest::mouseClick(handBack, Qt::LeftButton);
    ASSERT_TRUE(takeBack->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), edit);
    space();
    EXPECT_TRUE(takeBack->isVisible()) << "a space took control back";

    // Return in the reply box hides the box: the keyboard goes back to the application.
    QTest::mouseClick(takeBack, Qt::LeftButton);
    ASSERT_TRUE(reply->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), edit) << "typing would go into the reply box";
    QTest::mouseClick(reply, Qt::LeftButton);
    ASSERT_EQ(QApplication::focusWidget(), reply);
    QTest::keyClicks(reply, QStringLiteral("done"));
    QTest::keyClick(reply, Qt::Key_Return);
    ASSERT_TRUE(takeBack->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), edit);
    space();
    EXPECT_TRUE(takeBack->isVisible()) << "a space took control back";

    // Tab still reaches "Take back", and Space presses it.
    EXPECT_EQ(takeBack->focusPolicy(), Qt::TabFocus);
    takeBack->setFocus(Qt::TabFocusReason);
    ASSERT_EQ(QApplication::focusWidget(), takeBack);
    space();
    EXPECT_FALSE(takeBack->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), edit);
    QTest::mouseClick(handBack, Qt::LeftButton);
    text(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("close") } });
    EXPECT_FALSE(panel);
}

TEST_F(GuiTest, ALatePressLeavesTheKeyboardWithAnotherApplication)
{
    // Design 0171: a press handled after the user went elsewhere doesn't activate the window.
    text(QStringLiteral("app_handover"),
         { { QStringLiteral("to"), QStringLiteral("user") },
           { QStringLiteral("message"), QStringLiteral("Go") },
           { QStringLiteral("window"), QStringLiteral("form") } });
    const QPointer<QWidget> panel =
            form->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);
    auto *handBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    auto *takeBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverTakeBackButton"));
    ASSERT_TRUE(handBack && takeBack);
    QWidget elsewhere;
    elsewhere.resize(100, 100);
    elsewhere.show();
    elsewhere.activateWindow();
    ASSERT_TRUE(waitUntil([&elsewhere] { return elsewhere.isActiveWindow(); }));

    HandoverState::setApplicationStateForTests(Qt::ApplicationInactive);
    QTest::mouseClick(handBack, Qt::LeftButton);
    HandoverState::setApplicationStateForTests(std::nullopt);
    EXPECT_TRUE(takeBack->isVisible()) << "the press still counts";
    QCoreApplication::processEvents();
    EXPECT_TRUE(elsewhere.isActiveWindow());

    // While the application is active, a press activates its window, as before (0048).
    QTest::mouseClick(takeBack, Qt::LeftButton);
    QTest::mouseClick(handBack, Qt::LeftButton);
    EXPECT_TRUE(waitUntil([this] { return form->isActiveWindow(); }));
    text(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("close") } });
}

TEST_F(GuiTest, TheQuickReplyBoxGivesTheKeyboardBack)
{
    // Design 0171: Return in the reply box hides it; focus goes back to the application's
    // item, not into a hidden box.
    text(QStringLiteral("app_handover"),
         { { QStringLiteral("to"), QStringLiteral("user") },
           { QStringLiteral("message"), QStringLiteral("Type here") },
           { QStringLiteral("window"), QStringLiteral("Quick Window") } });
    auto *panel = quick->contentItem()->findChild<QQuickItem *>(
            QStringLiteral("sondeHandoverPanel"), Qt::FindDirectChildrenOnly);
    ASSERT_TRUE(panel);
    const auto *handBack = panel->findChild<QQuickItem *>(QStringLiteral("sondeHandoverButton"));
    auto *reply = panel->findChild<QQuickItem *>(QStringLiteral("sondeHandoverReply"));
    auto *input = quick->findChild<QQuickItem *>(QStringLiteral("input"));
    ASSERT_TRUE(handBack && reply && input);
    ASSERT_TRUE(waitUntil([handBack] { return handBack->y() > 0; }));
    const auto clickAt = [this](QQuickItem *item) {
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        QTest::mouseClick(quick.get(), Qt::LeftButton, { }, at.toPoint());
    };

    quick->requestActivate();
    ASSERT_TRUE(waitUntil([this] { return quick->isActive(); }));
    input->forceActiveFocus(); // the panel is as wide as this window, and covers it
    ASSERT_EQ(quick->activeFocusItem(), input);
    clickAt(reply);
    ASSERT_EQ(quick->activeFocusItem(), reply);
    QTest::keyClick(quick.get(), Qt::Key_Return);
    EXPECT_FALSE(panel->property("usersTurn").toBool());
    EXPECT_EQ(quick->activeFocusItem(), input);
    text(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("close") } });
}

TEST_F(GuiTest, HandoverPanelGoesWithItsWindow)
{
    // A window closed with the panel in it, the user's turn: the panel goes with it, control
    // goes back to the agent, and nothing reaches the half-destroyed panel (the chaos test
    // found that it did).
    auto window = std::make_unique<QWidget>();
    window->setObjectName(QStringLiteral("doomedWindow"));
    window->resize(400, 300);
    window->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window.get()));
    const QString t = text(QStringLiteral("app_handover"),
                           { { QStringLiteral("to"), QStringLiteral("user") },
                             { QStringLiteral("message"), QStringLiteral("Your turn") },
                             { QStringLiteral("window"), QStringLiteral("doomedWindow") } });
    ASSERT_TRUE(t.startsWith(QStringLiteral("The user has control"))) << t.toStdString();
    const QPointer<QWidget> panel =
            window->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);

    window.reset();
    EXPECT_FALSE(panel);
    // Design 0092: the handover event says so, for an agent waiting on it.
    const QJsonObject events =
            call(QStringLiteral("event_read"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } } });
    const QString said = resultText(events);
    EXPECT_TRUE(said.contains(QStringLiteral("window closed, so control went back to the agent")))
            << said.toStdString();
    EXPECT_TRUE(said.contains(QStringLiteral("\"windowClosed\": true"))) << said.toStdString();
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("button") },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(buttonClicks, 1);
    // The agent can show it again, in another window.
    const QString again = text(QStringLiteral("app_handover"),
                               { { QStringLiteral("to"), QStringLiteral("agent") },
                                 { QStringLiteral("message"), QStringLiteral("Working") },
                                 { QStringLiteral("window"), QStringLiteral("form") } });
    EXPECT_TRUE(again.startsWith(QStringLiteral("You have control"))) << again.toStdString();
}

TEST(HandoverLifetime, ThePanelGoesWithItsServer)
{
    // The server destroyed while its panel shows: the panel must not outlive the
    // state it shows (it would read it on its next paint, and when it goes).
    Sonde::installWidgetsIntegration();
    QWidget window;
    window.setObjectName(QStringLiteral("outlivingWindow"));
    window.resize(400, 300);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QPointer<QWidget> panel;
    {
        Server server;
        Sonde::installStandardTools(server);
        const QString name = uniqueName(QStringLiteral("handover"));
        ASSERT_TRUE(server.listenLocal(name));
        LocalClient client(name);
        client.initialize();
        const QString t = client.callToolText(
                QStringLiteral("app_handover"),
                { { QStringLiteral("to"), QStringLiteral("user") },
                  { QStringLiteral("message"), QStringLiteral("Your turn") },
                  { QStringLiteral("window"), QStringLiteral("outlivingWindow") } });
        ASSERT_TRUE(t.startsWith(QStringLiteral("The user has control"))) << t.toStdString();
        panel = window.findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
        ASSERT_TRUE(panel);
    }
    EXPECT_FALSE(panel);
}
