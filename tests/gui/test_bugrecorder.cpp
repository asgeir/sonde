// Recording a bug in a QA build (design 0055): a tester records with the hand-over panel, on a
// server that never listens and has no tools, and the recording is saved as a repro script,
// its data and a screenshot.

#include "guifixture.h"
#include "person.h"

#include <sonde/bugrecorder.h>
#include <sonde/logeventsource.h>
#include <sonde/reproscript.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QRegularExpression>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImage>
#include <QtQml/QQmlComponent>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <memory>

using namespace SondeTest;

namespace {

/// @brief @p file's text.
QString readText(const QString &file)
{
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

/// @brief The script's lines that aren't comments or blank: the steps and checks.
QStringList codeLines(const QString &script)
{
    QStringList out;
    for (const QString &line : script.split(u'\n')) {
        if (!line.isEmpty() && !line.startsWith(QStringLiteral("//")))
            out << line;
    }
    return out;
}

} // namespace

/// @brief A QA build: a form, and a server that never listens, with only a bug recorder.
class BugRecorderTest : public ::testing::Test
{
protected:
    /// @brief Builds the form and the recorder, saving into a temporary directory.
    void SetUp() override
    {
        Sonde::installWidgetsIntegration();
        qa = std::make_unique<Sonde::Server>();
        qa->addEventSource(new Sonde::LogEventSource);
        window = std::make_unique<QWidget>();
        window->setWindowTitle(QStringLiteral("QA Form"));
        auto *layout = new QVBoxLayout(window.get());
        coupon = new QLineEdit;
        coupon->setObjectName(QStringLiteral("couponEdit"));
        apply = new QPushButton(QStringLiteral("Apply"));
        apply->setObjectName(QStringLiteral("applyCoupon"));
        layout->addWidget(coupon);
        layout->addWidget(apply);
        layout->addWidget(new QLabel(QStringLiteral("Total: 0.00")));
        QObject::connect(apply, &QPushButton::clicked, apply,
                         [this] { qInfo("coupon %s rejected", qPrintable(coupon->text())); });
        window->resize(420, 460);
        window->show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(window.get()));
        bugs = std::make_unique<Sonde::BugRecorder>(*qa);
        ASSERT_TRUE(folder.isValid());
        bugs->setDirectory(folder.path());
    }
    /// @brief Destroys the recorder and the form before the server.
    void TearDown() override
    {
        bugs.reset();
        window.reset();
        qa.reset();
    }
    /// @brief The panel's widget called @p name.
    QWidget *panelPart(const QString &name) const { return window->findChild<QWidget *>(name); }
    /// @brief The one recording folder saved, or an empty string.
    QString savedFolder() const
    {
        const QStringList folders =
                QDir(folder.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        return folders.size() == 1 ? folder.filePath(folders.first()) : QString();
    }
    /// @brief The panel's heading.
    QString heading() const
    {
        const auto labels =
                panelPart(QStringLiteral("sondeHandoverPanel"))->findChildren<QLabel *>();
        return labels.isEmpty() ? QString() : labels.at(0)->text();
    }

    QTemporaryDir folder; ///< Where recordings are saved.
    std::unique_ptr<Sonde::Server> qa; ///< Never listens.
    std::unique_ptr<QWidget> window; ///< The form.
    QLineEdit *coupon = nullptr; ///< "couponEdit".
    QPushButton *apply = nullptr; ///< "applyCoupon".
    std::unique_ptr<Sonde::BugRecorder> bugs; ///< Under test.
    Person person; ///< The tester.
};

TEST_F(BugRecorderTest, ATesterRecordsAndSavesWithoutAServerListening)
{
    ASSERT_TRUE(bugs->start(window->windowHandle()));
    ASSERT_NE(panelPart(QStringLiteral("sondeHandoverPanel")), nullptr);
    EXPECT_EQ(heading(), QStringLiteral("Recording a bug"));
    EXPECT_TRUE(bugs->isRecording());

    person.click(coupon);
    person.type(coupon, QStringLiteral("SAVE10"));
    person.click(apply);
    // The tester says what went wrong in the panel's field, and presses "Stop and save":
    // neither is a step.
    auto *note = qobject_cast<QLineEdit *>(panelPart(QStringLiteral("sondeHandoverReply")));
    ASSERT_NE(note, nullptr);
    person.click(note);
    person.type(note, QStringLiteral("The total stays at 0.00"));
    person.click(panelPart(QStringLiteral("sondeHandoverButton")));

    EXPECT_FALSE(bugs->isRecording());
    EXPECT_EQ(heading(), QStringLiteral("Bug recording saved"));
    const QString saved = savedFolder();
    ASSERT_FALSE(saved.isEmpty());
    const QString script = readText(saved + QStringLiteral("/repro.js"));
    EXPECT_TRUE(script.contains(QStringLiteral("// What went wrong: \"The total stays at 0.00\".")))
            << script.toStdString();
    EXPECT_TRUE(script.contains(QStringLiteral("\"QA Form\" was 420 x 460.")))
            << script.toStdString();
    EXPECT_TRUE(script.contains(
            QStringLiteral("input_text({ object: \"#couponEdit\", text: \"SAVE10\" });")))
            << script.toStdString();
    EXPECT_TRUE(script.contains(QStringLiteral("coupon SAVE10 rejected"))) << script.toStdString();
    EXPECT_FALSE(script.contains(QStringLiteral("sondeHandover"))) << script.toStdString();
    EXPECT_FALSE(script.contains(QStringLiteral("start();"))) << script.toStdString();

    // The steps are written as sonde record writes them; only the header differs.
    const QJsonObject data =
            QJsonDocument::fromJson(readText(saved + QStringLiteral("/recording.json")).toUtf8())
                    .object();
    EXPECT_EQ(data.value(QStringLiteral("note")).toString(),
              QStringLiteral("The total stays at 0.00"));
    EXPECT_EQ(codeLines(script), codeLines(Sonde::reproScript(data)));

    const QImage end(saved + QStringLiteral("/end.png"));
    ASSERT_FALSE(end.isNull());
    EXPECT_EQ(end.size(), QSize(420, 460));

    // A QA build: nothing listened, and there was nothing to call but the event tools every
    // server has, which only read its own buffer.
    EXPECT_FALSE(qa->isListeningHttp());
    EXPECT_FALSE(qa->isListeningLocal());
    QStringList tools = qa->toolNames();
    tools.sort();
    EXPECT_EQ(tools, (QStringList{ QStringLiteral("event_read"), QStringLiteral("event_wait") }));
}

TEST_F(BugRecorderTest, DiscardingWritesNothing)
{
    ASSERT_TRUE(bugs->start(window->windowHandle()));
    person.click(apply);
    person.click(panelPart(QStringLiteral("sondeHandoverWithoutButton")));
    EXPECT_FALSE(bugs->isRecording());
    EXPECT_EQ(heading(), QStringLiteral("Bug recording discarded"));
    EXPECT_TRUE(savedFolder().isEmpty());
}

TEST_F(BugRecorderTest, ASaveHandlerTakesItInsteadOfAFolder)
{
    Sonde::BugReport got;
    bugs->setSaveHandler([&got](const Sonde::BugReport &report) {
        got = report;
        return QStringLiteral("Attached to a new report");
    });
    ASSERT_TRUE(bugs->start(window->windowHandle()));
    person.click(apply);
    const auto result = bugs->stop(QStringLiteral("rejected"));
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, QStringLiteral("Attached to a new report"));
    EXPECT_TRUE(got.script.contains(QStringLiteral("input_click({ object: \"#applyCoupon\" });")))
            << got.script.toStdString();
    EXPECT_TRUE(got.attachments.contains(QStringLiteral("end.png")));
    EXPECT_TRUE(savedFolder().isEmpty());
    const auto *message = qobject_cast<QLabel *>(panelPart(QStringLiteral("sondeHandoverMessage")));
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(message->text(), QStringLiteral("Attached to a new report"));
}

TEST_F(BugRecorderTest, TheApplicationsContextIsKeptFromTheStartAndTheEnd)
{
    const QTemporaryDir exercises;
    const QString exercise = exercises.filePath(QStringLiteral("harbour.exercise"));
    {
        QFile f(exercise);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("ships: 3\n");
    }
    QList<Sonde::BugRecording::Moment> asked;
    int clock = 100;
    bugs->setContextProvider([&](Sonde::BugRecording::Moment when) {
        asked << when;
        Sonde::BugContext context;
        context.values = { { QStringLiteral("simulationTime"), clock } };
        if (when == Sonde::BugRecording::Moment::Start)
            context.files = { exercise };
        return context;
    });
    ASSERT_TRUE(bugs->start(window->windowHandle()));
    clock = 250;
    person.click(apply);
    ASSERT_TRUE(bugs->stop());
    EXPECT_EQ(asked,
              (QList<Sonde::BugRecording::Moment>{ Sonde::BugRecording::Moment::Start,
                                                   Sonde::BugRecording::Moment::Stop }));
    const QString saved = savedFolder();
    const QString script = readText(saved + QStringLiteral("/repro.js"));
    EXPECT_TRUE(script.contains(QStringLiteral("// At the start: simulationTime 100.")))
            << script.toStdString();
    EXPECT_TRUE(script.contains(QStringLiteral("// At the end:   simulationTime 250.")))
            << script.toStdString();
    EXPECT_TRUE(script.contains(QStringLiteral("files/harbour.exercise"))) << script.toStdString();
    EXPECT_EQ(readText(saved + QStringLiteral("/files/harbour.exercise")),
              QStringLiteral("ships: 3\n"));
    const QJsonObject data =
            QJsonDocument::fromJson(readText(saved + QStringLiteral("/recording.json")).toUtf8())
                    .object();
    EXPECT_EQ(data.value(QStringLiteral("context"))
                      .toObject()
                      .value(QStringLiteral("end"))
                      .toObject()
                      .value(QStringLiteral("simulationTime"))
                      .toInt(),
              250);
}

TEST_F(GuiTest, ABugRecordingIsOneRecordingAtATime)
{
    // On the debug fixture's server, which listens and has the tools: recording a bug refuses
    // sonde record and app_handover "show", and they refuse it.
    Sonde::BugRecorder bugs(server);
    const QTemporaryDir saveIn;
    bugs.setDirectory(saveIn.path());
    ASSERT_TRUE(bugs.start(form->windowHandle()));
    const QJsonObject refused = client->request(QStringLiteral("sonde/recordStart"));
    EXPECT_TRUE(QJsonDocument(refused).toJson().contains("A bug is being recorded"))
            << QJsonDocument(refused).toJson().toStdString();
    EXPECT_TRUE(fails(QStringLiteral("app_handover"),
                      { { QStringLiteral("to"), QStringLiteral("show") } }));
    bugs.discard();

    ASSERT_TRUE(client->request(QStringLiteral("sonde/recordStart"))
                        .contains(QStringLiteral("result")));
    const auto started = bugs.start(form->windowHandle());
    ASSERT_FALSE(started);
    EXPECT_TRUE(started.error().message.contains(QStringLiteral("sonde record is recording")))
            << started.error().message.toStdString();
    client->request(QStringLiteral("sonde/recordStop"));
}

TEST_F(GuiTest, ABugIsRecordedInAQtQuickWindowToo)
{
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Window {
            title: "QA Quick"
            width: 360; height: 300; visible: true
            Rectangle { objectName: "box"; width: 100; height: 100; color: "steelblue" }
        }
    )",
                      QUrl());
    const std::unique_ptr<QObject> made(component.create());
    auto *quickWindow = qobject_cast<QQuickWindow *>(made.get());
    ASSERT_NE(quickWindow, nullptr) << component.errorString().toStdString();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(quickWindow));
    Sonde::BugRecorder bugs(server);
    const QTemporaryDir saveIn;
    bugs.setDirectory(saveIn.path());
    ASSERT_TRUE(bugs.start(quickWindow));
    const auto *panel = quickWindow->contentItem()->findChild<QQuickItem *>(
            QStringLiteral("sondeHandoverPanel"));
    ASSERT_NE(panel, nullptr);
    const auto result = bugs.stop(QStringLiteral("nothing happens"));
    ASSERT_TRUE(result) << result.error().message.toStdString();
    const QStringList folders = QDir(saveIn.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    ASSERT_EQ(folders.size(), 1);
    const QImage end(saveIn.filePath(folders.first() + QStringLiteral("/end.png")));
    EXPECT_EQ(end.size(), QSize(360, 300));
    EXPECT_TRUE(readText(saveIn.filePath(folders.first() + QStringLiteral("/repro.js")))
                        .contains(QStringLiteral("\"QA Quick\" was 360 x 300.")));
}

TEST(ReproScript, ALineBreakInANoteOrTheHeaderStaysInItsComment)
{
    const QJsonObject recording{
        { QStringLiteral("steps"),
          QJsonArray{
                  QJsonObject{
                          { QStringLiteral("call"), QStringLiteral("input_click") },
                          { QStringLiteral("args"),
                            QJsonObject{ { QStringLiteral("object"), QStringLiteral("#a") } } },
                          { QStringLiteral("note"), QStringLiteral("first\nnoted();") } },
                  QJsonObject{ { QStringLiteral("call"), QStringLiteral("input_text") },
                               { QStringLiteral("args"),
                                 QJsonObject{ { QStringLiteral("object"), QStringLiteral("#x*/y") },
                                              { QStringLiteral("text"), QString() } } },
                               { QStringLiteral("secret"), 0 } },
                  QJsonObject{ { QStringLiteral("call"),
                                 QStringLiteral("input_click({}); called(); //") },
                               { QStringLiteral("args"), QJsonObject{ } } } } },
        { QStringLiteral("secrets"), QJsonArray{ QStringLiteral("#x*/y") } },
        { QStringLiteral("loggedAfterLastStep"), QJsonArray{ QStringLiteral("done logged();") } }
    };
    Sonde::ReproScriptOptions options;
    options.header = { QStringLiteral("What went wrong: \"it broke\r\nheader();\".") };
    const QString script = Sonde::reproScript(recording, options);
    // Every line is a comment, a step, or empty: nothing a note held became code.
    const QStringList code = {
        QStringLiteral(R"(input_click({ object: "#a" });)"),
        QStringLiteral(
                R"(input_text({ object: "#x*/y", text: args[0] /* the password for #x* /y */ });)")
    };
    for (const QString &line : script.split(QRegularExpression(QStringLiteral("[\n\r  ]")))) {
        EXPECT_TRUE(line.isEmpty() || line.startsWith(QStringLiteral("//")) || code.contains(line))
                << line.toStdString() << "\n"
                << script.toStdString();
    }
    EXPECT_TRUE(script.contains(QStringLiteral("// a step with no tool to call: ")));
}

// Design 0092: a BugRecorder made before the standard tools shares their Recorder, so
// `sonde record` and the hand-over's recording can't run at once.
TEST(BugRecorderBeforeTools, OneRecorderServesBoth)
{
    Sonde::Server server;
    const Sonde::BugRecorder bug(server);
    Sonde::installStandardTools(server);
    int recorders = 0;
    for (const QObject *o : server.findChildren<QObject *>(Qt::FindDirectChildrenOnly)) {
        if (QByteArray(o->metaObject()->className()).endsWith("::Recorder"))
            ++recorders;
    }
    EXPECT_EQ(recorders, 1);
}
