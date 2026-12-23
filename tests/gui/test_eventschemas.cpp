// The schemas of the focus and handover sources' data (design 0075, decision 7): every event
// matches its source's schema. The core sources are in tests/core/test_eventschemas.cpp.

#include <sonde/eventsource.h>

#include "eventsource_p.h"
#include "guifixture.h"
#include "jsonschema.h"
#include "person.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QMenu>

#include <algorithm>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The widget-only fixture, collecting the events of one source.
class EventSchemaTest : public GuiTest
{
protected:
    bool withQuick() const override { return false; }

    /// @brief Collects the events of the source named @p sourceName from now on; returns it.
    EventSource *watch(const QString &sourceName)
    {
        for (EventSource *s : server.eventSources()) {
            if (s->name() == sourceName) {
                QObject::connect(s, &EventSource::eventOccurred, s,
                                 [this](const Event &e) { events << e; });
                return s;
            }
        }
        return nullptr;
    }

    /// @brief Checks @p source's schema itself, and each event's data against it.
    void expectMatch(const EventSource *source) const
    {
        const QJsonObject schema = Detail::eventDataSchema(source);
        const QStringList problems = schemaProblems(schema);
        EXPECT_TRUE(problems.isEmpty()) << problems.join(u'\n').toStdString();
        for (const Event &e : events) {
            const QStringList wrong = schemaMismatches(e.data, schema);
            EXPECT_TRUE(wrong.isEmpty()) << wrong.join(u'\n').toStdString() << "\nin "
                                         << QJsonDocument(e.data).toJson().toStdString();
        }
    }

    /// @brief Whether some event's data has @p field.
    bool seen(const QString &field) const
    {
        return std::any_of(events.cbegin(), events.cend(),
                           [&field](const Event &e) { return e.data.contains(field); });
    }

    /// @brief The panel's button that hands control over.
    QPushButton *handBack() const
    {
        return form->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    }

    /// @brief The panel's "Take back" button, in its heading row (design 0084).
    QPushButton *takeBack() const
    {
        return form->findChild<QPushButton *>(QStringLiteral("sondeHandoverTakeBackButton"));
    }

    /// @brief A menu opened by the test, closed by Escape, opened again and deleted later.
    void menuComesAndGoes()
    {
        auto *menu = new QMenu(form.get());
        menu->setObjectName(QStringLiteral("menu"));
        menu->setWindowTitle(QStringLiteral("Menu"));
        menu->addAction(QStringLiteral("Entry"));
        menu->popup(form->mapToGlobal(QPoint(20, 20)));
        ASSERT_TRUE(QTest::qWaitForWindowExposed(menu));
        ASSERT_FALSE(fails(QStringLiteral("input_keys"),
                           { { QStringLiteral("keys"), QStringLiteral("Escape") } }));
        menu->popup(form->mapToGlobal(QPoint(20, 20)));
        menu->deleteLater();
        ASSERT_TRUE(waitUntil([this] { return events.size() >= 4; }));
    }

    QList<Event> events; ///< The events collected.
    Person person; ///< At the keyboard.
};

} // namespace

TEST_F(EventSchemaTest, Focus)
{
    EventSource *source = watch(QStringLiteral("focus"));
    ASSERT_TRUE(source);
    check->setFocus(Qt::TabFocusReason);
    ASSERT_TRUE(waitUntil([this] { return !events.isEmpty(); }));
    button->setFocus(Qt::ShortcutFocusReason);
    ASSERT_TRUE(waitUntil([this] { return events.size() >= 2; }));
    // To nowhere, and back.
    button->clearFocus();
    ASSERT_TRUE(waitUntil([this] { return events.size() >= 3; }));
    edit->setFocus(Qt::MouseFocusReason);
    ASSERT_TRUE(waitUntil([this] { return events.size() >= 4; }));
    expectMatch(source);
}

// The windows source's, and a visibility watch's (design 0151).
TEST_F(EventSchemaTest, Windows)
{
    const EventSource *source = watch(QStringLiteral("windows"));
    ASSERT_TRUE(source);
    menuComesAndGoes();
    expectMatch(source);
    for (const char *field : { "by", "through", "title", "deleteLater" })
        EXPECT_TRUE(seen(QLatin1StringView(field))) << field;
}

TEST_F(EventSchemaTest, Visibility)
{
    const EventSource *source = watch(QStringLiteral("signals"));
    ASSERT_TRUE(source);
    ASSERT_FALSE(fails(QStringLiteral("signal_watch"),
                       { { QStringLiteral("object"), QStringLiteral("form") },
                         { QStringLiteral("signal"), QStringLiteral("visibility") } }));
    menuComesAndGoes();
    expectMatch(source);
    for (const char *field : { "watch", "by", "through" })
        EXPECT_TRUE(seen(QLatin1StringView(field))) << field;
}

TEST_F(EventSchemaTest, Handover)
{
    EventSource *source = watch(QStringLiteral("handover"));
    ASSERT_TRUE(source);
    auto *password = new QLineEdit(form.get());
    password->setObjectName(QStringLiteral("password"));
    password->setEchoMode(QLineEdit::Password);
    // Under the edit: the panel covers the bottom of the window.
    qobject_cast<QVBoxLayout *>(form->layout())->insertWidget(1, password);
    password->show();

    // To the user and back, with a reply; and taken back.
    ASSERT_FALSE(fails(QStringLiteral("app_handover"),
                       { { QStringLiteral("to"), QStringLiteral("user") },
                         { QStringLiteral("window"), QStringLiteral("form") } }));
    ASSERT_TRUE(handBack());
    form->findChild<QLineEdit *>(QStringLiteral("sondeHandoverReply"))
            ->setText(QStringLiteral("done"));
    person.click(handBack());
    ASSERT_TRUE(waitUntil([this] { return !events.isEmpty(); }));
    person.click(takeBack());
    ASSERT_TRUE(waitUntil([this] { return events.size() >= 2; }));
    person.click(handBack());
    ASSERT_TRUE(waitUntil([this] { return events.size() >= 3; }));

    // A turn shown, with a password typed: steps.
    ASSERT_FALSE(fails(QStringLiteral("app_handover"),
                       { { QStringLiteral("to"), QStringLiteral("show") },
                         { QStringLiteral("window"), QStringLiteral("form") } }));
    person.click(edit);
    person.type(edit, QStringLiteral("SAVE10"));
    person.click(password);
    person.type(password, QStringLiteral("hunter2"));
    person.click(button);
    person.click(handBack());
    ASSERT_TRUE(waitUntil([this] { return seen(QStringLiteral("steps")); }));

    // A turn shown, and not shared.
    ASSERT_FALSE(fails(QStringLiteral("app_handover"),
                       { { QStringLiteral("to"), QStringLiteral("show") },
                         { QStringLiteral("window"), QStringLiteral("form") } }));
    person.click(button);
    auto *without = form->findChild<QPushButton *>(QStringLiteral("sondeHandoverWithoutButton"));
    ASSERT_TRUE(without);
    person.click(without);
    ASSERT_TRUE(waitUntil([this] { return seen(QStringLiteral("discarded")); }));

    expectMatch(source);
    const bool secret = std::any_of(events.cbegin(), events.cend(), [](const Event &e) {
        const QJsonArray steps = e.data.value(QStringLiteral("steps")).toArray();
        return std::any_of(steps.cbegin(), steps.cend(), [](const QJsonValue &s) {
            return s.toObject().contains(QStringLiteral("secret"));
        });
    });
    EXPECT_TRUE(secret);
    // stepsLeftOut takes more than 200 steps: not here.
    EXPECT_TRUE(seen(QStringLiteral("loggedAfterLastStep")));
}
