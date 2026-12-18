// What an input changed in its window (design 0130): the input tools, object_invoke and
// object_set end their replies with the changes, ranked, and their count in `changes`, and
// keep the state before them as the snapshot "input".

#include "guifixture.h"

#include <QtCore/QJsonArray>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLayout>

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
    const QStringList changes = changesOf(r);
    const qsizetype textLine =
            indexOf(changes, QStringLiteral("QLabel#status: text \"Not pressed\" -> \"Pressed"));
    const qsizetype sizeLine = indexOf(changes, QStringLiteral("QLabel#status: sizeHint"));
    ASSERT_GE(textLine, 0) << changes.join(u'\n').toStdString();
    ASSERT_GE(sizeLine, 0) << changes.join(u'\n').toStdString();
    EXPECT_LT(textLine, sizeLine) << "the text before its size hint";
    EXPECT_EQ(countOf(r), changes.size()) << "the count, and every line in the text";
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
