// Which windows are shown, hidden and deleted, and by which code (design 0151): the `windows`
// source, signal_watch's `visibility`, and what an input's reply lists of them.

#include "guifixture.h"

#include <sonde/eventsource.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QWindow>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QMenu>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolTip>

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>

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

/// @brief Hides @p widget, as an application's function would.
SONDE_TEST_NOINLINE void hideForTheUser(QWidget *widget)
{
    widget->hide();
    g_after = g_after + 1;
}

/// @brief Shows @p widget.
SONDE_TEST_NOINLINE void showForTheUser(QWidget *widget)
{
    widget->show();
    g_after = g_after + 1;
}

/// @brief Deletes @p widget.
SONDE_TEST_NOINLINE void deleteForTheUser(const QWidget *widget)
{
    delete widget; // NOLINT(cppcoreguidelines-owning-memory): what is tested
    g_after = g_after + 1;
}

/// @brief A dialog of the application's own class, with a destructor of its own.
class ReportDialog : public QDialog
{
    Q_OBJECT
public:
    using QDialog::QDialog;
    Q_DISABLE_COPY_MOVE(ReportDialog)
    ~ReportDialog() override { g_after = g_after + 1; }
};

/// @brief A @p Base whose objects, one at a time, all have the same address, as an allocator
///        often gives a new object that of the last one deleted.
template <typename Base>
class InTheSamePlace : public Base
{
public:
    using Base::Base;
    /// @brief The place. Not inlined: GCC 16 warned that it is never allocated, although
    ///        nothing frees it.
    SONDE_TEST_NOINLINE static void *operator new(std::size_t size)
    {
        alignas(std::max_align_t) static std::array<std::byte, 256> place;
        return size <= place.size() ? place.data() : nullptr;
    }
    /// @brief Nothing to free.
    static void operator delete(void * /*object*/) { }
};

/// @brief The fixture, with the events of windows and watches at hand.
class VisibilityTest : public GuiTest
{
protected:
    /// @brief Where the log is now.
    qint64 now()
    {
        return data(call(QStringLiteral("event_read"), { { QStringLiteral("limit"), 0 } }))
                .value(QStringLiteral("lastSequence"))
                .toInteger();
    }
    /// @brief The events of @p source after @p since, whatever is due having happened.
    QJsonArray eventsAfter(qint64 since, const QString &source = QStringLiteral("windows"))
    {
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        return data(call(QStringLiteral("event_read"),
                         { { QStringLiteral("sources"), QJsonArray{ source } },
                           { QStringLiteral("sinceSequence"), since } }))
                .value(QStringLiteral("events"))
                .toArray();
    }
    /// @brief The messages of @p events, for comparing and for a failure's message.
    static std::string messages(const QJsonArray &events)
    {
        QStringList lines;
        for (const auto &e : events)
            lines << e.toObject().value(QStringLiteral("message")).toString();
        return lines.join(u'\n').toStdString();
    }
    /// @brief The events after @p since with their stacks, for a failure's message.
    std::string stacksAfter(qint64 since)
    {
        const QJsonObject result =
                call(QStringLiteral("event_read"),
                     { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("windows") } },
                       { QStringLiteral("sinceSequence"), since },
                       { QStringLiteral("stacks"), true } });
        return messages(data(result).value(QStringLiteral("events")).toArray());
    }
    /// @brief The messages without the ids and the code behind them.
    static std::string what(const QJsonArray &events)
    {
        QStringList lines;
        for (const auto &e : events) {
            const QString line = e.toObject().value(QStringLiteral("message")).toString();
            lines << line.section(u' ', 1).section(QStringLiteral("; "), 0, 0);
        }
        return lines.join(u'\n').toStdString();
    }
    /// @brief The function in @p key ("by" or "through") of the only event of @p events.
    static std::string function(const QJsonArray &events, const char *key)
    {
        return events.first()
                .toObject()
                .value(QStringLiteral("data"))
                .toObject()
                .value(QLatin1StringView(key))
                .toObject()
                .value(QStringLiteral("function"))
                .toString()
                .toStdString();
    }
    /// @brief Watches the visibility at and below @p object. @return The watch's id.
    int watch(const QString &object)
    {
        const QJsonObject result =
                call(QStringLiteral("signal_watch"),
                     { { QStringLiteral("object"), object },
                       { QStringLiteral("signal"), QStringLiteral("visibility") } });
        EXPECT_FALSE(result.value(QStringLiteral("isError")).toBool())
                << QJsonDocument(result).toJson().toStdString();
        return data(result).value(QStringLiteral("watch")).toInt();
    }
    /// @brief Calls input tool @p tool, which must work. @return Its reply.
    QString act(const QString &tool, const QJsonObject &args)
    {
        const QJsonObject result = call(tool, args);
        const QString reply = result.value(QStringLiteral("content"))
                                      .toArray()
                                      .first()
                                      .toObject()
                                      .value(QStringLiteral("text"))
                                      .toString();
        EXPECT_FALSE(result.value(QStringLiteral("isError")).toBool()) << reply.toStdString();
        return reply;
    }
    /// @brief A visible menu of the form's, with one entry.
    QMenu *openMenu()
    {
        auto *menu = new QMenu(form.get());
        menu->setObjectName(QStringLiteral("contextMenu"));
        menu->addAction(QStringLiteral("Entry"));
        menu->popup(form->mapToGlobal(QPoint(20, 20)));
        EXPECT_TRUE(QTest::qWaitForWindowExposed(menu));
        return menu;
    }
    /// @brief A visible dialog of the form's.
    ReportDialog *openDialog()
    {
        auto *dialog = new ReportDialog(form.get());
        dialog->setObjectName(QStringLiteral("report"));
        dialog->setWindowTitle(QStringLiteral("Report"));
        auto *box = new QDialogButtonBox(QDialogButtonBox::Ok, dialog);
        auto *inside = new QVBoxLayout(dialog);
        inside->addWidget(box);
        QObject::connect(box, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
        dialog->open();
        EXPECT_TRUE(QTest::qWaitForWindowExposed(dialog));
        return dialog;
    }
    /// @brief The structured data of @p result.
    static QJsonObject data(const QJsonObject &result)
    {
        return result.value(QStringLiteral("structuredContent")).toObject();
    }
};

/// @brief The same without the QML window.
class VisibilityWidgetsTest : public VisibilityTest
{
protected:
    bool withQuick() const override { return false; }
};

/// @brief An object with a signal called `visibility`.
class Lighthouse : public QWidget
{
    Q_OBJECT
public:
    using QWidget::QWidget;
Q_SIGNALS:
    /// @brief How far one sees.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names it _t1
    void visibility(int miles);
};

} // namespace

TEST_F(VisibilityWidgetsTest, AWindowSaysWhichCodeShowedAndHidIt)
{
    QDialog tool(form.get());
    tool.setObjectName(QStringLiteral("tool"));
    tool.setWindowTitle(QStringLiteral("Tool"));
    const qint64 since = now();
    showForTheUser(&tool);
    const QJsonArray shown = eventsAfter(since);
    ASSERT_EQ(what(shown), "QDialog#tool \"Tool\" shown") << messages(shown);
    EXPECT_NE(function(shown, "by").find("showForTheUser"), std::string::npos) << messages(shown);
    const QJsonObject d = shown.first().toObject().value(QStringLiteral("data")).toObject();
    EXPECT_EQ(d.value(QStringLiteral("class")).toString(), QStringLiteral("QDialog"));
    EXPECT_EQ(d.value(QStringLiteral("title")).toString(), QStringLiteral("Tool"));
    EXPECT_EQ(d.value(QStringLiteral("type")).toString(), QStringLiteral("Dialog"));

    const qint64 later = now();
    hideForTheUser(&tool);
    const QJsonArray hidden = eventsAfter(later);
    ASSERT_EQ(what(hidden), "QDialog#tool \"Tool\" hidden") << messages(hidden);
    EXPECT_NE(function(hidden, "by").find("hideForTheUser"), std::string::npos) << messages(hidden);
}

// Through the tools: a test that clicked by itself would be the application's code.
TEST_F(VisibilityWidgetsTest, AMenuSaysWhatOfQtsClosedIt)
{
    const auto closedBy = [this](const QString &tool, const QJsonObject &args) {
        const std::unique_ptr<QMenu> menu(openMenu());
        const qint64 since = now();
        act(tool, args);
        const QJsonArray events = eventsAfter(since);
        EXPECT_EQ(what(events), "QMenu#contextMenu hidden") << messages(events);
        return messages(events);
    };
    const std::string clicked =
            closedBy(QStringLiteral("input_click"),
                     { { QStringLiteral("object"), QStringLiteral("contextMenu") } });
    EXPECT_NE(clicked.find("; through QMenu::mouseReleaseEvent()"), std::string::npos) << clicked;
    const std::string escaped = closedBy(QStringLiteral("input_keys"),
                                         { { QStringLiteral("keys"), QStringLiteral("Escape") } });
    EXPECT_NE(escaped.find("; through QMenu::keyPressEvent()"), std::string::npos) << escaped;
    const std::string outside = closedBy(QStringLiteral("input_click"),
                                         { { QStringLiteral("object"), QStringLiteral("list") } });
    EXPECT_NE(outside.find("; through QMenu::mousePressEvent()"), std::string::npos) << outside;
}

// The question the design began with: a menu that the application's own code closed.
TEST_F(VisibilityWidgetsTest, AMenuThatATimerClosedNamesTheApplicationsFunction)
{
    QMenu *menu = openMenu();
    const qint64 since = now();
    QTimer::singleShot(0, menu, [menu] { hideForTheUser(menu); });
    const QJsonArray events = eventsAfter(since);
    ASSERT_EQ(what(events), "QMenu#contextMenu hidden") << messages(events);
    EXPECT_NE(function(events, "by").find("hideForTheUser"), std::string::npos) << messages(events);
    EXPECT_TRUE(function(events, "through").empty()) << messages(events);
}

TEST_F(VisibilityWidgetsTest, ADialogAcceptedByItsButtonIsQtsDoing)
{
    const ReportDialog *dialog = openDialog();
    dialog->findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Ok)
            ->setObjectName(QStringLiteral("ok"));
    const qint64 since = now();
    act(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("ok") } });
    const QJsonArray events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_NE(messages(events).find("Button::mouseReleaseEvent()"), std::string::npos)
            << stacksAfter(since);
}

// What was handling an event isn't blamed for what happens in an event loop it runs, nor after
// it has returned.
TEST_F(VisibilityWidgetsTest, AnInputEventIsntBlamedForWhatComesLater)
{
    ReportDialog *dialog = openDialog();
    dialog->hide();
    dialog->setModal(false); // or it blocks the click on the form
    dialog->show();
    QObject::connect(button, &QPushButton::clicked, dialog, [dialog] {
        QMetaObject::invokeMethod(dialog, "hide", Qt::QueuedConnection);
        QCoreApplication::processEvents();
        g_after = g_after + 1;
    });
    qint64 since = now();
    act(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("button") } });
    QJsonArray events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_EQ(messages(events).find("mouseReleaseEvent"), std::string::npos) << messages(events);

    dialog->show();
    act(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("edit") } });
    since = now();
    QMetaObject::invokeMethod(dialog, "hide", Qt::QueuedConnection);
    events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_EQ(messages(events).find("; "), std::string::npos) << messages(events);
}

// Its class is its own, though a mere QDialog is left when Qt hides it, and its destructor
// isn't what deleted it.
TEST_F(VisibilityWidgetsTest, ADeletedDialogSaysWhoDeletedIt)
{
    const ReportDialog *dialog = openDialog();
    const qint64 since = now();
    deleteForTheUser(dialog);
    const QJsonArray events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_NE(messages(events).find("ReportDialog#report \"Report\" deleted; by "),
              std::string::npos)
            << messages(events);
    EXPECT_NE(function(events, "by").find("deleteForTheUser"), std::string::npos)
            << messages(events);
}

// Hidden by a signal of an object that is being destroyed, a window isn't deleted itself.
TEST_F(VisibilityWidgetsTest, AWindowHiddenByAnothersDestructionIsntDeleted)
{
    QDialog tool(form.get());
    tool.setObjectName(QStringLiteral("tool"));
    tool.show();
    const auto *owner = new QDialog(form.get());
    QObject::connect(owner, &QObject::destroyed, &tool, &QWidget::hide);
    const qint64 since = now();
    deleteForTheUser(owner);
    const QJsonArray events = eventsAfter(since);
    EXPECT_EQ(what(events), "QDialog#tool hidden") << stacksAfter(since);
}

// A watch ends with its object, not with the next one at its address.
TEST_F(VisibilityWidgetsTest, AWatchLeavesTheNextObjectAtItsAddressAlone)
{
    auto *first = new InTheSamePlace<QDialog>(form.get());
    first->setObjectName(QStringLiteral("first"));
    watch(QStringLiteral("first"));
    const qint64 since = now();
    delete first; // NOLINT(cppcoreguidelines-owning-memory): what is tested
    const std::unique_ptr<QDialog> second(new InTheSamePlace<QDialog>(form.get()));
    ASSERT_EQ(static_cast<const void *>(second.get()), static_cast<const void *>(first));
    second->show();
    const QJsonArray events = eventsAfter(since, QStringLiteral("signals"));
    EXPECT_EQ(messages(events).find("shown"), std::string::npos) << messages(events);
}

// Nor is it said of the next window that deleteLater() deleted it.
TEST_F(VisibilityWidgetsTest, DeletedLaterIsntSaidOfTheNextWindowAtItsAddress)
{
    auto *first = new InTheSamePlace<QWindow>;
    first->deleteLater();
    QCoreApplication::sendPostedEvents(first, QEvent::DeferredDelete);
    auto second = std::make_unique<InTheSamePlace<QWindow>>();
    ASSERT_EQ(static_cast<const void *>(second.get()), static_cast<const void *>(first));
    second->show();
    const qint64 since = now();
    second.reset();
    const QJsonArray events = eventsAfter(since);
    EXPECT_EQ(what(events), "QWindow deleted") << messages(events);
}

TEST_F(VisibilityWidgetsTest, WithoutStacksTheEventsStay)
{
    server.setStackSampling(StackSampling::Off);
    const ReportDialog *dialog = openDialog();
    const qint64 since = now();
    deleteForTheUser(dialog);
    const QJsonArray events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_NE(messages(events).find("ReportDialog#report \"Report\" deleted"), std::string::npos)
            << messages(events);
    EXPECT_EQ(messages(events).find("; "), std::string::npos) << messages(events);
}

TEST_F(VisibilityWidgetsTest, DeletedLaterSaysSo)
{
    ReportDialog *dialog = openDialog();
    const qint64 since = now();
    dialog->deleteLater();
    ASSERT_TRUE(waitUntil([&] { return !eventsAfter(since).isEmpty(); }));
    const QJsonArray events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_NE(messages(events).find("deleted from the event loop (deleteLater())"),
              std::string::npos)
            << messages(events);
}

// A closed window's deletion says nothing new.
TEST_F(VisibilityWidgetsTest, AHiddenWindowsDeletionIsNoEvent)
{
    ReportDialog *dialog = openDialog();
    dialog->close();
    const qint64 since = now();
    deleteForTheUser(dialog);
    EXPECT_EQ(messages(eventsAfter(since)), "");
}

TEST_F(VisibilityWidgetsTest, AWindowWithManyChildrenIsOneEvent)
{
    auto *window = new QWidget;
    window->setObjectName(QStringLiteral("many"));
    for (int i = 0; i < 200; ++i)
        new QLabel(QStringLiteral("label"), window);
    qint64 since = now();
    showForTheUser(window);
    EXPECT_EQ(what(eventsAfter(since)), "QWidget#many shown");
    since = now();
    hideForTheUser(window);
    EXPECT_EQ(what(eventsAfter(since)), "QWidget#many hidden");
    showForTheUser(window);
    since = now();
    deleteForTheUser(window);
    EXPECT_EQ(what(eventsAfter(since)), "QWidget#many deleted") << stacksAfter(since);
}

// A dialog goes with the window that it belongs to.
TEST_F(VisibilityWidgetsTest, AWindowTakesItsDialogsWithIt)
{
    auto *window = new QWidget;
    window->setObjectName(QStringLiteral("owner"));
    window->show();
    auto *panel = new QWidget(window);
    auto *dialog = new QDialog(panel);
    dialog->show();
    const qint64 since = now();
    deleteForTheUser(window);
    EXPECT_EQ(what(eventsAfter(since)), "QWidget#owner deleted") << stacksAfter(since);
}

TEST_F(VisibilityWidgetsTest, AVisibleDialogGoesWithAPanelThatIsntReported)
{
    auto *panel = new QWidget(form.get());
    auto *dialog = new QDialog(panel);
    dialog->setObjectName(QStringLiteral("orphan"));
    dialog->show();
    const qint64 since = now();
    deleteForTheUser(panel);
    EXPECT_EQ(what(eventsAfter(since)), "QDialog#orphan deleted") << stacksAfter(since);
}

TEST_F(VisibilityWidgetsTest, MinimisingIsNotHiding)
{
    const qint64 since = now();
    form->showMinimized();
    QCoreApplication::processEvents();
    form->showNormal();
    EXPECT_EQ(messages(eventsAfter(since)), "");
}

TEST_F(VisibilityWidgetsTest, ATooltipIsNoEvent)
{
    const qint64 since = now();
    QToolTip::showText(form->mapToGlobal(QPoint(5, 5)), QStringLiteral("a tip"), form.get());
    ASSERT_TRUE(QToolTip::isVisible());
    QToolTip::hideText();
    ASSERT_TRUE(waitUntil([] { return !QToolTip::isVisible(); }));
    EXPECT_EQ(messages(eventsAfter(since)), "");
}

// Its window was visible before the server was there.
TEST_F(VisibilityWidgetsTest, AWindowThatWasThereFirstIsKnown)
{
    const ReportDialog *dialog = openDialog();
    Server second;
    installStandardTools(second);
    QStringList heard;
    for (const EventSource *source : second.eventSources()) {
        if (source->name() == QLatin1StringView("windows")) {
            QObject::connect(source, &EventSource::eventOccurred, &second,
                             [&heard](const Event &e) { heard << e.message; });
        }
    }
    deleteForTheUser(dialog);
    ASSERT_TRUE(waitUntil([&heard] { return !heard.isEmpty(); }));
    EXPECT_TRUE(
            heard.constFirst().contains(QStringLiteral("ReportDialog#report \"Report\" deleted")))
            << heard.constFirst().toStdString();
}

TEST_F(VisibilityWidgetsTest, AWatchCoversWhatIsCreatedLater)
{
    const int id = watch(QStringLiteral("form"));
    auto *late = new QGroupBox;
    late->setObjectName(QStringLiteral("late"));
    for (int i = 0; i < 20; ++i)
        new QLabel(QStringLiteral("label"), late);
    form->layout()->addWidget(late);
    ASSERT_TRUE(waitUntil([late] { return late->isVisible(); }));
    const qint64 since = now();
    hideForTheUser(late);
    showForTheUser(late);
    const QJsonArray events = eventsAfter(since, QStringLiteral("signals"));
    EXPECT_EQ(what(events), "QGroupBox#late hidden\nQGroupBox#late shown") << messages(events);
    EXPECT_NE(function(events, "by").find("hideForTheUser"), std::string::npos) << messages(events);
    const QJsonObject d = events.first().toObject().value(QStringLiteral("data")).toObject();
    EXPECT_EQ(d.value(QStringLiteral("watch")).toInt(), id);
    EXPECT_EQ(d.value(QStringLiteral("signal")).toString(), QStringLiteral("visibility"));
    EXPECT_EQ(d.value(QStringLiteral("arguments")).toArray(),
              QJsonArray{ QStringLiteral("hidden") });
    // It isn't a window.
    EXPECT_EQ(messages(eventsAfter(since)), "");

    const qint64 later = now();
    ASSERT_FALSE(fails(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), id } }));
    hideForTheUser(late);
    EXPECT_EQ(messages(eventsAfter(later, QStringLiteral("signals"))), "");
    EXPECT_TRUE(fails(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), id } }));
}

TEST_F(VisibilityWidgetsTest, AWatchReportsAVisibleChildsDeletionOnce)
{
    auto *panel = new QGroupBox;
    panel->setObjectName(QStringLiteral("panel"));
    auto *inner = new QWidget(panel);
    for (int i = 0; i < 20; ++i)
        new QLabel(QStringLiteral("label"), inner);
    form->layout()->addWidget(panel);
    ASSERT_TRUE(waitUntil([panel] { return panel->isVisible(); }));
    watch(QStringLiteral("form"));
    qint64 since = now();
    deleteForTheUser(panel);
    const QJsonArray events = eventsAfter(since, QStringLiteral("signals"));
    ASSERT_EQ(what(events), "QGroupBox#panel deleted") << messages(events);
    EXPECT_NE(function(events, "by").find("deleteForTheUser"), std::string::npos)
            << messages(events);
    since = now();
    deleteForTheUser(hiddenLabel);
    EXPECT_EQ(messages(eventsAfter(since, QStringLiteral("signals"))), "");
}

TEST_F(VisibilityWidgetsTest, AWatchSeesATabSwitched)
{
    auto *tabs = new QTabWidget;
    for (const char *page : { "first", "second" }) {
        auto *widget = new QWidget;
        widget->setObjectName(QLatin1StringView(page));
        new QLabel(QStringLiteral("label"), widget);
        tabs->addTab(widget, QLatin1StringView(page));
    }
    form->layout()->addWidget(tabs);
    ASSERT_TRUE(waitUntil([tabs] { return tabs->isVisible(); }));
    watch(QStringLiteral("form"));
    const qint64 since = now();
    tabs->setCurrentIndex(1);
    const std::string seen = what(eventsAfter(since, QStringLiteral("signals")));
    EXPECT_NE(seen.find("QWidget#first hidden"), std::string::npos) << seen;
    EXPECT_NE(seen.find("QWidget#second shown"), std::string::npos) << seen;
    EXPECT_EQ(seen.find("QLabel"), std::string::npos) << seen;
}

TEST_F(VisibilityWidgetsTest, AHiddenPanelsChildSaysThatItWasntOnTheScreen)
{
    auto *panel = new QWidget;
    auto *child = new QLabel(QStringLiteral("label"), panel);
    child->setObjectName(QStringLiteral("child"));
    form->layout()->addWidget(panel);
    ASSERT_TRUE(waitUntil([child] { return child->isVisible(); }));
    panel->hide();
    watch(QStringLiteral("form"));
    const qint64 since = now();
    child->hide();
    EXPECT_EQ(what(eventsAfter(since, QStringLiteral("signals"))),
              "QLabel#child hidden (what it is in is hidden)");
}

TEST_F(VisibilityWidgetsTest, AWatchEndsWithItsObject)
{
    auto *panel = new QWidget;
    panel->setObjectName(QStringLiteral("panel"));
    form->layout()->addWidget(panel);
    ASSERT_TRUE(waitUntil([panel] { return panel->isVisible(); }));
    watch(QStringLiteral("panel"));
    const qint64 since = now();
    deleteForTheUser(panel);
    const QJsonArray events = eventsAfter(since, QStringLiteral("signals"));
    ASSERT_EQ(events.size(), 2) << messages(events);
    EXPECT_NE(messages(events).find("QWidget#panel deleted; by "), std::string::npos)
            << messages(events);
    EXPECT_NE(messages(events).find("QWidget#panel was destroyed; watch"), std::string::npos)
            << messages(events);
    EXPECT_TRUE(fails(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), 1 } }));
}

TEST_F(VisibilityWidgetsTest, ASignalOfThatNameIsWatchedInstead)
{
    auto *lighthouse = new Lighthouse;
    lighthouse->setObjectName(QStringLiteral("lighthouse"));
    form->layout()->addWidget(lighthouse);
    ASSERT_TRUE(waitUntil([lighthouse] { return lighthouse->isVisible(); }));
    watch(QStringLiteral("lighthouse"));
    const qint64 since = now();
    lighthouse->hide();
    EXPECT_EQ(messages(eventsAfter(since, QStringLiteral("signals"))), "");
    Q_EMIT lighthouse->visibility(12);
    EXPECT_EQ(what(eventsAfter(since, QStringLiteral("signals"))),
              "Lighthouse#lighthouse visibility(12)");
}

TEST_F(VisibilityWidgetsTest, WhatIsNoWidgetHasNoVisibility)
{
    auto *plain = new QObject(form.get());
    plain->setObjectName(QStringLiteral("plain"));
    const QJsonObject result = call(QStringLiteral("signal_watch"),
                                    { { QStringLiteral("object"), QStringLiteral("plain") },
                                      { QStringLiteral("signal"), QStringLiteral("visibility") } });
    EXPECT_TRUE(result.value(QStringLiteral("isError")).toBool());
}

// Who hears of an event may delete more, or end the watch.
TEST_F(VisibilityWidgetsTest, AListenerMayDeleteAndUnwatch)
{
    const ReportDialog *dialog = openDialog();
    ReportDialog *other = openDialog();
    const int id = watch(QStringLiteral("form"));
    for (const EventSource *source : server.eventSources()) {
        if (source->name() == QLatin1StringView("windows")) {
            QObject::connect(
                    source, &EventSource::eventOccurred, form.get(),
                    [other = QPointer<QDialog>(other)](const Event &) { delete other.data(); });
        }
    }
    const qint64 since = now();
    deleteForTheUser(dialog);
    ASSERT_TRUE(waitUntil([&] { return eventsAfter(since).size() >= 2; }));
    EXPECT_EQ(eventsAfter(since).size(), 2) << messages(eventsAfter(since));
    EXPECT_FALSE(fails(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), id } }));
}

// An input's reply lists what the application did, not that a clicked menu closed.
TEST_F(VisibilityWidgetsTest, AnInputsReplyListsWhatTheApplicationClosed)
{
    openMenu();
    QString reply = act(QStringLiteral("input_keys"),
                        { { QStringLiteral("keys"), QStringLiteral("Escape") } });
    EXPECT_FALSE(reply.contains(QStringLiteral("contextMenu hidden"))) << reply.toStdString();

    auto *dialog = new QDialog(form.get());
    dialog->setObjectName(QStringLiteral("answer"));
    QObject::connect(button, &QPushButton::clicked, dialog, [dialog] { showForTheUser(dialog); });
    reply = act(QStringLiteral("input_click"),
                { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_TRUE(reply.contains(QStringLiteral("QDialog#answer shown; by "))) << reply.toStdString();
}

// Widgets that nobody watches cost a comparison or two: a ratio on this machine.
TEST_F(VisibilityWidgetsTest, AWidgetThatIsntWatchedCostsLittle)
{
    const auto run = [this] {
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 2000; ++i) {
            check->hide();
            check->show();
        }
        return static_cast<double>(timer.nsecsElapsed());
    };
    QList<EventSource *> filters;
    for (EventSource *source : server.eventSources()) {
        if (source->name() == QLatin1StringView("windows"))
            filters << source;
    }
    ASSERT_EQ(filters.size(), 1);
    run();
    double with = run();
    double without = with * 1000;
    for (int i = 0; i < 5; ++i) {
        with = std::min(with, run());
        qApp->removeEventFilter(filters.constFirst());
        without = std::min(without, run());
        qApp->installEventFilter(filters.constFirst());
    }
    RecordProperty("ratio", QString::number(with / without, 'f', 2).toStdString());
    EXPECT_LT(with, without * 4) << with << " ns against " << without << " ns";
}

TEST_F(VisibilityTest, AQuickWindowNamesTheQmlThatClosedIt)
{
    QQmlComponent component(&engine);
    component.setData(R"(import QtQuick
Window {
    objectName: "tools"
    title: "Tools"
    width: 100; height: 100
    function dismiss() {
        visible = false
    }
})",
                      QUrl(QStringLiteral("qrc:/Tools.qml")));
    std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow *>(component.create()));
    ASSERT_TRUE(window) << component.errorString().toStdString();
    qint64 since = now();
    window->show();
    EXPECT_NE(messages(eventsAfter(since)).find("#tools \"Tools\" shown"), std::string::npos)
            << messages(eventsAfter(since));
    since = now();
    QMetaObject::invokeMethod(window.get(), "dismiss");
    const QJsonArray events = eventsAfter(since);
    ASSERT_EQ(events.size(), 1) << messages(events);
    EXPECT_NE(messages(events).find("#tools \"Tools\" hidden; by dismiss() (Tools.qml:7)"),
              std::string::npos)
            << messages(events);
    window->show();
    since = now();
    window.reset();
    const QJsonArray deleted = eventsAfter(since);
    ASSERT_EQ(deleted.size(), 1) << messages(deleted);
    EXPECT_NE(messages(deleted).find("#tools \"Tools\" deleted"), std::string::npos)
            << messages(deleted);
}

#include "test_visibility.moc"
