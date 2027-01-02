// What an input changed in its window (design 0130): the input tools, object_invoke and
// object_set end their replies with the changes, ranked, and their count in `changes`, and
// keep the state before them as the snapshot "input".

#include "guifixture.h"
#include "inputchanges_p.h"

#include <sonde/objecttree.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtGui/QAction>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLayout>
#include <QtWidgets/QStatusBar>

#include <algorithm>
#include <atomic>

using namespace SondeTest;

namespace {

/// @brief The reply's text: its structured content's $message, else its text block.
QString messageOf(const QJsonObject &result)
{
    const QJsonObject s = result.value(QStringLiteral("structuredContent")).toObject();
    if (s.contains(QStringLiteral("$message")))
        return s.value(QStringLiteral("$message")).toString();
    return result.value(QStringLiteral("content"))
            .toArray()
            .at(0)
            .toObject()
            .value(QStringLiteral("text"))
            .toString();
}

/// @brief The change lines of the reply's "Changed:" block, without their indent.
QStringList changesOf(const QJsonObject &result)
{
    const QString message = messageOf(result);
    const qsizetype at = message.indexOf(QStringLiteral("\nChanged:\n"));
    if (at < 0)
        return { };
    QStringList lines;
    for (const QString &line : message.mid(at + 10).split(u'\n')) {
        if (!line.startsWith(QStringLiteral("  ")))
            break;
        lines << line.mid(2);
    }
    return lines;
}

/// @brief The reply's structured `changes` count, or -1 if it has none.
int countOf(const QJsonObject &result)
{
    return result.value(QStringLiteral("structuredContent"))
            .toObject()
            .value(QStringLiteral("changes"))
            .toInt(-1);
}

/// @brief The index of the first of @p lines containing @p part, or -1.
qsizetype indexOf(const QStringList &lines, const QString &part)
{
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines.at(i).contains(part))
            return i;
    }
    return -1;
}

/// @brief An object of the application's with a `visible` of its own, which counts its reads.
class OwnVisible : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool visible READ isVisible CONSTANT)

public:
    using QObject::QObject;
    /// @brief Whether it is; counts.
    bool isVisible() const
    {
        ++reads;
        return false;
    }
    mutable int reads = 0; ///< How often it was asked.
};

/// @brief A root that says it is visible, and notes which threads asked.
class VisibleRoot : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool visible READ isVisible CONSTANT)

public:
    /// @brief Whether it is visible: always, noting the thread that asked.
    bool isVisible() const
    {
        if (QThread::currentThread() != thread())
            readElsewhere.store(true);
        return true;
    }

    /// @brief Whether a thread other than its own read `visible`.
    mutable std::atomic<bool> readElsewhere{ false };
};

/// @brief An application's own object, whose getter counts its calls, as KCodecAction's
///        crashed when nothing had set it up (design 0133).
class CountingGetter : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString codec READ codec)

public:
    using QObject::QObject;

    /// @brief The value, counting the call.
    QString codec() const
    {
        ++reads;
        return QStringLiteral("utf-8");
    }

    /// @brief How many times codec() was called.
    mutable int reads = 0;
};

} // namespace

/// @brief The widget-only fixture, with a status label the button sets.
class InputChanges : public GuiTest
{
protected:
    /// @brief Without the QML window.
    bool withQuick() const override { return false; }

    /// @brief The fixture's form, with the status label below it.
    void SetUp() override
    {
        GuiTest::SetUp();
        status = new QLabel(QStringLiteral("Not pressed"));
        status->setObjectName(QStringLiteral("status"));
        form->layout()->addWidget(status);
        QObject::connect(button, &QPushButton::clicked, status,
                         [this] { status->setText(QStringLiteral("Pressed, and a longer text")); });
        QCoreApplication::processEvents();
    }

    QLabel *status = nullptr; ///< Label "status", which a press of the button sets.
};

TEST_F(InputChanges, AClickSaysWhatItChangedMostTellingFirst)
{
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(QStringLiteral("\nChanged:\n"))) << message.toStdString();
    // The label's new text comes first, though the label's size hint changed too, and on
    // some platforms so did the whole form's size, so it may not be among the ten shown.
    const QStringList changes = changesOf(r);
    EXPECT_EQ(indexOf(changes, QStringLiteral("QLabel#status: text \"Not pressed\" -> \"Pressed")),
              0)
            << changes.join(u'\n').toStdString();
    const QJsonObject diff = call(QStringLiteral("state_diff"),
                                  { { QStringLiteral("from"), QStringLiteral("input") },
                                    { QStringLiteral("maxChanges"), 1000 } })
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject();
    QStringList all;
    for (const auto &v : diff.value(QStringLiteral("changeList")).toArray())
        all << v.toString();
    EXPECT_GE(indexOf(all, QStringLiteral("QLabel#status: sizeHint")), 0)
            << all.join(u'\n').toStdString();
    EXPECT_GE(countOf(r), qMin(changes.size(), 10)) << "the count, at least the lines shown";
}

TEST_F(InputChanges, AMinimumSizeHintIsCountedWithSizesNotListed)
{
    // The press changes the label's text, so its minimumSizeHint, and its tool tip, an
    // ordinary value: the tip is listed, and the size hint, whatever its case, is counted
    // with the sizes and positions (design 0199, D2).
    QObject::connect(button, &QPushButton::clicked, status,
                     [this] { status->setToolTip(QStringLiteral("pressed")); });
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QStringList changes = changesOf(r);
    EXPECT_GE(indexOf(changes, QStringLiteral("QLabel#status: toolTip")), 0)
            << changes.join(u'\n').toStdString();
    EXPECT_EQ(indexOf(changes, QStringLiteral("QLabel#status: minimumSizeHint")), -1)
            << changes.join(u'\n').toStdString();
    EXPECT_TRUE(messageOf(r).contains(QStringLiteral("\nSizes and positions changed in ")))
            << messageOf(r).toStdString();
}

TEST_F(InputChanges, SizesAndPositionsAreCountedNotListed)
{
    // Design 0199: a label whose text grows changes its size hints, and perhaps its and the
    // form's geometry; none of it is listed, the objects are counted, and `changes` still
    // counts every change (D4).
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QStringList changes = changesOf(r);
    for (const QString &p : { QStringLiteral(": sizeHint "), QStringLiteral(": minimumSizeHint "),
                              QStringLiteral(": geometry "), QStringLiteral(": size "),
                              QStringLiteral(": rect "), QStringLiteral(": width ") }) {
        EXPECT_EQ(indexOf(changes, p), -1) << p.toStdString() << changes.join(u'\n').toStdString();
    }
    const QJsonObject structured = r.value(QStringLiteral("structuredContent")).toObject();
    const int moved = structured.value(QStringLiteral("geometryChanges")).toInt(-1);
    ASSERT_GE(moved, 1) << QJsonDocument(structured).toJson().constData();
    EXPECT_TRUE(messageOf(r).contains(
            QStringLiteral("\nSizes and positions changed in %1 object(s): state_diff {\"from\": "
                           "\"input\"}")
                    .arg(moved)))
            << messageOf(r).toStdString();
    EXPECT_GT(countOf(r), changes.size()) << "the text's change, and the sizes not listed";
}

TEST_F(InputChanges, AnInputThatOnlyResizesSaysSo)
{
    // Not the label's text: the press then changes only sizes.
    QObject::disconnect(button, &QPushButton::clicked, status, nullptr);
    QObject::connect(button, &QPushButton::clicked, status,
                     [this] { status->setMinimumWidth(status->width() + 40); });
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString message = messageOf(r);
    EXPECT_FALSE(message.contains(QStringLiteral("\nChanged:"))) << message.toStdString();
    EXPECT_TRUE(message.contains(QStringLiteral("\nOnly sizes and positions changed, in ")))
            << message.toStdString();
    EXPECT_GE(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("geometryChanges"))
                      .toInt(),
              1);
}

TEST_F(InputChanges, NewAndGoneObjectsOfOneClassShareALine)
{
    // Design 0199, D3: three labels the press adds to the form, and then takes away.
    QList<QPointer<QLabel>> added;
    QObject::disconnect(button, &QPushButton::clicked, status, nullptr);
    QObject::connect(button, &QPushButton::clicked, form.get(), [this, &added] {
        if (added.isEmpty()) {
            for (int i = 0; i < 3; ++i) {
                auto *l = new QLabel(QStringLiteral("added %1").arg(i));
                form->layout()->addWidget(l);
                added << l;
            }
        } else {
            qDeleteAll(added);
            added.clear();
        }
    });
    const QStringList made =
            changesOf(call(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("button") } }));
    const auto isNewLabel = [](const QString &line) {
        return line.startsWith(QStringLiteral("+ ")) && line.contains(QStringLiteral(" QLabel"));
    };
    ASSERT_EQ(std::count_if(made.begin(), made.end(), isNewLabel), 1)
            << made.join(u'\n').toStdString();
    EXPECT_GE(indexOf(made, QStringLiteral(" QLabel and 2 more like it in ")), 0)
            << made.join(u'\n').toStdString();
    EXPECT_TRUE(made.at(indexOf(made, QStringLiteral(" QLabel and 2 more like it in ")))
                        .endsWith(QStringLiteral("(new)")))
            << made.join(u'\n').toStdString();

    const QStringList gone =
            changesOf(call(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("button") } }));
    const auto at = indexOf(gone, QStringLiteral(" QLabel and 2 more like it in "));
    ASSERT_GE(at, 0) << gone.join(u'\n').toStdString();
    EXPECT_TRUE(gone.at(at).startsWith(QStringLiteral("- "))) << gone.at(at).toStdString();
    EXPECT_TRUE(gone.at(at).endsWith(QStringLiteral("(gone)"))) << gone.at(at).toStdString();
}

TEST_F(InputChanges, FocusIsLeftOutSinceTheReplyGivesItAlready)
{
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("check") } });
    const QStringList changes = changesOf(r);
    EXPECT_GE(indexOf(changes, QStringLiteral("QCheckBox#check: checked false -> true")), 0)
            << changes.join(u'\n').toStdString();
    EXPECT_EQ(indexOf(changes, QStringLiteral(": focus ")), -1)
            << changes.join(u'\n').toStdString();
}

TEST_F(InputChanges, NothingChangedIsSaid)
{
    const QJsonObject r = call(QStringLiteral("object_set"),
                               { { QStringLiteral("object"), QStringLiteral("check") },
                                 { QStringLiteral("property"), QStringLiteral("checked") },
                                 { QStringLiteral("value"), false } });
    EXPECT_TRUE(messageOf(r).endsWith(QStringLiteral("\nNothing changed in the window.")))
            << messageOf(r).toStdString();
    EXPECT_TRUE(changesOf(r).isEmpty());
    EXPECT_EQ(countOf(r), 0);
}

TEST_F(InputChanges, AStatusBarsMessageIsAChange)
{
    auto *bar = new QStatusBar;
    bar->setObjectName(QStringLiteral("bar"));
    form->layout()->addWidget(bar);
    bar->showMessage(QStringLiteral("Ready"));
    button->disconnect(status);
    QObject::connect(button, &QPushButton::clicked, bar,
                     [bar] { bar->showMessage(QStringLiteral("Type a name first")); });
    QCoreApplication::processEvents();

    const QStringList changes =
            changesOf(call(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("button") } }));
    EXPECT_EQ(indexOf(changes,
                      QStringLiteral("QStatusBar#bar: currentMessage \"Ready\" -> "
                                     "\"Type a name first\"")),
              0)
            << changes.join(u'\n').toStdString();
    const QString inspected =
            messageOf(call(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("bar") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("currentMessage: \"Type a name first\"")))
            << inspected.toStdString();
}

TEST_F(InputChanges, ObjectSetAndObjectInvokeSayWhatTheyChanged)
{
    const QJsonObject set = call(QStringLiteral("object_set"),
                                 { { QStringLiteral("object"), QStringLiteral("slider") },
                                   { QStringLiteral("property"), QStringLiteral("value") },
                                   { QStringLiteral("value"), 40 } });
    EXPECT_GE(indexOf(changesOf(set), QStringLiteral("QSlider#slider: value 0 -> 40")), 0)
            << messageOf(set).toStdString();
    const QJsonObject invoked = call(QStringLiteral("object_invoke"),
                                     { { QStringLiteral("object"), QStringLiteral("button") },
                                       { QStringLiteral("method"), QStringLiteral("click") } });
    EXPECT_GE(indexOf(changesOf(invoked), QStringLiteral("QLabel#status: text")), 0)
            << messageOf(invoked).toStdString();
}

TEST_F(InputChanges, ATimedInvokeKeepsItsDurationWithTheChanges)
{
    // The changes follow the message, and the duration stays (design 0178).
    const QJsonObject invoked = call(QStringLiteral("object_invoke"),
                                     { { QStringLiteral("object"), QStringLiteral("button") },
                                       { QStringLiteral("method"), QStringLiteral("click") },
                                       { QStringLiteral("timed"), true } });
    const QString message = messageOf(invoked);
    EXPECT_TRUE(message.startsWith(QStringLiteral("Invoked click() in "))) << message.toStdString();
    EXPECT_FALSE(message.contains(QStringLiteral("$message"))) << message.toStdString();
    EXPECT_GE(indexOf(changesOf(invoked), QStringLiteral("QLabel#status: text")), 0)
            << message.toStdString();
    EXPECT_TRUE(invoked.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .contains(QStringLiteral("durationMs")))
            << message.toStdString();
}

TEST_F(InputChanges, AnotherThreadsRootIsNotRead)
{
    // object_set on an object in no window compares the visible roots; a root of another
    // thread is that thread's to read, its "visible" too (design 0059).
    auto *far = new VisibleRoot;
    far->setObjectName(QStringLiteral("farRoot"));
    QThread thread;
    thread.start();
    far->moveToThread(&thread);
    const QPointer<QObject> exposed(far);
    Sonde::ObjectTree::addRootsProvider(QStringLiteral("test-far-root"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    QObject model;
    model.setObjectName(QStringLiteral("looseModel"));
    Sonde::ObjectTree::addRootsProvider(QStringLiteral("test-loose-model"),
                                        [&model] { return QObjectList{ &model }; });
    const QJsonObject set = call(QStringLiteral("object_set"),
                                 { { QStringLiteral("object"), QStringLiteral("looseModel") },
                                   { QStringLiteral("property"), QStringLiteral("objectName") },
                                   { QStringLiteral("value"), QStringLiteral("looseModel2") } });
    EXPECT_TRUE(messageOf(set).contains(QStringLiteral("the visible windows")))
            << messageOf(set).toStdString();
    Sonde::ObjectTree::addRootsProvider(QStringLiteral("test-far-root"),
                                        [] { return QObjectList{ }; });
    Sonde::ObjectTree::addRootsProvider(QStringLiteral("test-loose-model"),
                                        [] { return QObjectList{ }; });
    thread.quit();
    thread.wait();
    EXPECT_FALSE(far->readElsewhere.load()) << "the main thread read another thread's root";
    delete far;
}

TEST_F(InputChanges, TheRestAreInStateDiffFromInput)
{
    QList<QLabel *> labels;
    for (int i = 0; i < 12; ++i) {
        auto *l = new QLabel(QStringLiteral("before %1").arg(i));
        form->layout()->addWidget(l);
        labels << l;
    }
    QObject::connect(button, &QPushButton::clicked, form.get(), [labels] {
        for (QLabel *l : labels)
            l->setText(l->text() + QStringLiteral(", after"));
    });
    QCoreApplication::processEvents();
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(QStringLiteral(" more: state_diff {\"from\": \"input\"})")))
            << message.toStdString();
    EXPECT_EQ(changesOf(r).size(), 11) << "ten changes, and the line saying there are more";
    EXPECT_GE(countOf(r), 12);
    const QJsonObject diff = call(QStringLiteral("state_diff"),
                                  { { QStringLiteral("from"), QStringLiteral("input") },
                                    { QStringLiteral("maxChanges"), 1000 } })
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject();
    int texts = 0;
    for (const auto &v : diff.value(QStringLiteral("changeList")).toArray())
        texts += v.toString().contains(QStringLiteral(", after\"")) ? 1 : 0;
    EXPECT_EQ(texts, 12) << "every label's new text, though the reply showed ten lines";
}

TEST_F(InputChanges, AWindowThatOpensIsNamed)
{
    QWidget other;
    other.setWindowTitle(QStringLiteral("Other Window"));
    QObject::connect(button, &QPushButton::clicked, &other, [&other] { other.show(); });
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_GE(indexOf(changesOf(r), QStringLiteral("+ window")), 0) << messageOf(r).toStdString();
    EXPECT_TRUE(messageOf(r).contains(QStringLiteral("\"Other Window\" (opened)")))
            << messageOf(r).toStdString();
}

TEST_F(InputChanges, WhatScrolledIsNotRepeated)
{
    const QJsonObject r = call(QStringLiteral("input_scroll"),
                               { { QStringLiteral("object"), QStringLiteral("list") },
                                 { QStringLiteral("deltaY"), 3 } });
    const QString message = messageOf(r);
    ASSERT_TRUE(message.contains(QStringLiteral("\nScrolled:\n"))) << message.toStdString();
    EXPECT_EQ(indexOf(changesOf(r), QStringLiteral("QScrollBar: value ")), -1)
            << message.toStdString();
    EXPECT_EQ(indexOf(changesOf(r), QStringLiteral("QScrollBar: sliderPosition ")), -1)
            << message.toStdString();
    EXPECT_TRUE(message.endsWith(QStringLiteral("\nNothing else changed in the window.")))
            << message.toStdString();
}

TEST_F(InputChanges, AWindowWithTooManyObjectsIsNotCompared)
{
    for (int i = 0; i < 600; ++i)
        new QObject(status);
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(QStringLiteral("\nNot compared: "))) << message.toStdString();
    EXPECT_TRUE(message.contains(QStringLiteral("more than 500"))) << message.toStdString();
    EXPECT_EQ(countOf(r), -1) << "no count for a window not compared";
}

// Design 0138: the walk before an input has a budget; past it, the input isn't compared.
TEST_F(InputChanges, AWindowThatTakesLongerThanTheBudgetIsNotCompared)
{
    // A budget of 0 has passed when the walk starts, whatever the machine's speed.
    Sonde::Detail::InputChanges::setBudgetForTests(0);
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    Sonde::Detail::InputChanges::setBudgetForTests(Sonde::Detail::kInputBudgetMs);
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(QStringLiteral(
            "\nNot compared: reading the window took more than 0 ms; to see what changed, use "
            "state_snapshot and state_diff.")))
            << message.toStdString();
    EXPECT_EQ(countOf(r), -1) << "no count for a window not compared";
    EXPECT_EQ(status->text(), QStringLiteral("Pressed, and a longer text"))
            << "the input went ahead";
    const QJsonObject again = call(QStringLiteral("input_click"),
                                   { { QStringLiteral("object"), QStringLiteral("check") } });
    EXPECT_GE(indexOf(changesOf(again), QStringLiteral("QCheckBox#check: checked false -> true")),
              0)
            << "compared again within the budget: " << messageOf(again).toStdString();
}

// The review of 1.21.0: the walk after an input has a budget too, since the input may have
// made many objects; the state before it is kept.
TEST_F(InputChanges, AWalkAfterTheInputThatTakesTooLongIsGivenUp)
{
    // Set by the click itself, so only the walk after it has none left.
    QObject::connect(button, &QPushButton::clicked, form.get(),
                     [] { Sonde::Detail::InputChanges::setBudgetForTests(0); });
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    Sonde::Detail::InputChanges::setBudgetForTests(Sonde::Detail::kInputBudgetMs);
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(QStringLiteral(
            "\nNot compared: reading the window after the input took more than 0 ms; to see what "
            "changed, use state_diff {\"from\": \"input\"}.")))
            << message.toStdString();
    EXPECT_EQ(countOf(r), -1);
    const QJsonObject diff = call(QStringLiteral("state_diff"),
                                  { { QStringLiteral("from"), QStringLiteral("input") } });
    EXPECT_TRUE(messageOf(diff).contains(QStringLiteral("change(s) from input to now")))
            << messageOf(diff).toStdString();
}

// The review of 1.21.0: the snapshot before an input reads less than state_snapshot does, so
// comparing the two would list what only one of them read.
TEST_F(InputChanges, TheInputSnapshotIsNotComparedWithAFullOne)
{
    call(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString full = call(QStringLiteral("state_snapshot"))
                                 .value(QStringLiteral("structuredContent"))
                                 .toObject()
                                 .value(QStringLiteral("snapshot"))
                                 .toString();
    for (const auto &[from, to] : { std::pair{ QStringLiteral("input"), full },
                                    std::pair{ full, QStringLiteral("input") } }) {
        const QJsonObject r =
                call(QStringLiteral("state_diff"),
                     { { QStringLiteral("from"), from }, { QStringLiteral("to"), to } });
        EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
        EXPECT_TRUE(messageOf(r).contains(QStringLiteral("can't be compared")))
                << messageOf(r).toStdString();
    }
}

// The review of 1.21.0: a `visible` the application's own class declares isn't read.
TEST_F(InputChanges, AnInputDoesNotReadTheApplicationsOwnVisible)
{
    const OwnVisible own(form.get());
    call(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_EQ(own.reads, 0);
}

// Design 0137: what is under a hidden widget isn't compared, nor are QActions, so a
// window whose hidden menus and actions are most of it is still compared.
TEST_F(InputChanges, WhatIsUnderAHiddenWidgetIsNotCountedOrCompared)
{
    auto *panel = new QWidget(form.get());
    panel->setObjectName(QStringLiteral("panel"));
    panel->hide();
    auto *inner = new QLabel(QStringLiteral("inner before"), panel);
    for (int i = 0; i < 600; ++i)
        new QObject(panel);
    QObject::connect(button, &QPushButton::clicked, inner,
                     [inner] { inner->setText(QStringLiteral("inner after")); });
    QCoreApplication::processEvents();
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString message = messageOf(r);
    EXPECT_FALSE(message.contains(QStringLiteral("\nNot compared: "))) << message.toStdString();
    EXPECT_EQ(indexOf(changesOf(r), QStringLiteral("QLabel#status: text")), 0)
            << message.toStdString();
    EXPECT_FALSE(message.contains(QStringLiteral("inner after"))) << message.toStdString();
}

TEST_F(InputChanges, QActionsAreNotCountedOrCompared)
{
    QList<QAction *> actions;
    for (int i = 0; i < 600; ++i)
        actions << new QAction(QStringLiteral("action %1").arg(i), form.get());
    QAction *toggled = actions.first();
    toggled->setObjectName(QStringLiteral("toggled"));
    toggled->setCheckable(true);
    QObject::connect(button, &QPushButton::clicked, toggled, [toggled] { toggled->toggle(); });
    QCoreApplication::processEvents();
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QString message = messageOf(r);
    EXPECT_FALSE(message.contains(QStringLiteral("\nNot compared: "))) << message.toStdString();
    EXPECT_EQ(indexOf(changesOf(r), QStringLiteral("QAction")), -1) << message.toStdString();
}

TEST_F(InputChanges, AWidgetTheInputShowsIsAChangeAndWhatIsInItIsNotNew)
{
    auto *panel = new QWidget(form.get());
    panel->setObjectName(QStringLiteral("panel"));
    form->layout()->addWidget(panel);
    panel->hide();
    new QLabel(QStringLiteral("inside"), panel);
    QObject::connect(button, &QPushButton::clicked, panel, &QWidget::show);
    QCoreApplication::processEvents();
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QStringList changes = changesOf(r);
    EXPECT_GE(indexOf(changes, QStringLiteral("QWidget#panel: visible false -> true")), 0)
            << messageOf(r).toStdString();
    EXPECT_EQ(indexOf(changes, QStringLiteral("(new")), -1) << messageOf(r).toStdString();
    const QJsonObject diff = call(QStringLiteral("state_diff"),
                                  { { QStringLiteral("from"), QStringLiteral("input") },
                                    { QStringLiteral("maxChanges"), 1000 } })
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject();
    QStringList all;
    for (const auto &v : diff.value(QStringLiteral("changeList")).toArray())
        all << v.toString();
    EXPECT_EQ(indexOf(all, QStringLiteral("(new")), -1) << all.join(u'\n').toStdString();
}

TEST_F(InputChanges, WhatIsInAWidgetTheInputHidesIsNotGone)
{
    auto *panel = new QWidget(form.get());
    panel->setObjectName(QStringLiteral("panel"));
    form->layout()->addWidget(panel);
    new QLabel(QStringLiteral("inside"), panel);
    panel->show();
    QObject::connect(button, &QPushButton::clicked, panel, &QWidget::hide);
    QCoreApplication::processEvents();
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    const QStringList changes = changesOf(r);
    EXPECT_GE(indexOf(changes, QStringLiteral("QWidget#panel: visible true -> false")), 0)
            << messageOf(r).toStdString();
    EXPECT_EQ(indexOf(changes, QStringLiteral("(gone")), -1) << messageOf(r).toStdString();
    const QJsonObject diff = call(QStringLiteral("state_diff"),
                                  { { QStringLiteral("from"), QStringLiteral("input") },
                                    { QStringLiteral("maxChanges"), 1000 } })
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject();
    QStringList all;
    for (const auto &v : diff.value(QStringLiteral("changeList")).toArray())
        all << v.toString();
    EXPECT_EQ(indexOf(all, QStringLiteral("(gone")), -1) << all.join(u'\n').toStdString();
}

TEST_F(InputChanges, AnInputRunsNoGetterOfTheApplications)
{
    auto *own = new CountingGetter(form.get());
    own->setObjectName(QStringLiteral("own"));
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_GE(indexOf(changesOf(r), QStringLiteral("QLabel#status: text")), 0)
            << messageOf(r).toStdString();
    EXPECT_EQ(own->reads, 0) << "an input read the application's own property";
    call(QStringLiteral("object_invoke"),
         { { QStringLiteral("object"), QStringLiteral("button") },
           { QStringLiteral("method"), QStringLiteral("click") } });
    EXPECT_EQ(own->reads, 0) << "object_invoke read the application's own property";
    // An agent that asks for the state gets all of it.
    call(QStringLiteral("state_snapshot"), { { QStringLiteral("root"), QStringLiteral("own") } });
    EXPECT_GT(own->reads, 0) << "state_snapshot left the application's property out";
}

/// @brief With the QML window, whose `clicks` a click on the box counts.
class QuickInputChanges : public GuiTest
{
};

TEST_F(QuickInputChanges, APropertyDeclaredInQmlIsStillCompared)
{
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("boxArea") } });
    EXPECT_GE(indexOf(changesOf(r), QStringLiteral("quickWin: clicks 0 -> 1")), 0)
            << messageOf(r).toStdString();
}

#include "test_inputchanges.moc"
