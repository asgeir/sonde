// The instruments, compiled-in template libraries, template settings, and what each window's
// `sonde` object gives (design 0034).

#include "guifixture.h"

#include <sonde/eventsource.h>
#include <sonde/objecttree.h>
#include <sonde/qmlwindowtools.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QStringListModel>
#include <QtCore/QTemporaryDir>
#include <QtQml/QJSValue>
#include <QtQml/QQmlEngine>
#include <QtWidgets/QListView>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief GuiTest with the libraries and the trust file in a temporary directory.
class InstrumentTest : public GuiTest
{
protected:
    /// @brief Points Sonde at the temporary libraries and trust file.
    void SetUp() override
    {
        ASSERT_TRUE(tmp.isValid());
        m_saved = { qgetenv("SONDE_QML_LIBRARY"), qgetenv("XDG_CONFIG_HOME"),
                    qgetenv("SONDE_TRUST_FILE") };
        QDir().mkpath(projectDir());
        qputenv("SONDE_QML_LIBRARY", projectDir().toUtf8());
        qputenv("XDG_CONFIG_HOME", tmp.filePath(QStringLiteral("config")).toUtf8());
        qunsetenv("SONDE_TRUST_FILE");
        GuiTest::SetUp();
        installQmlWindowTools(server);
    }

    /// @brief Closes the windows and restores the environment.
    void TearDown() override
    {
        call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
        GuiTest::TearDown();
        restore("SONDE_QML_LIBRARY", m_saved.at(0));
        restore("XDG_CONFIG_HOME", m_saved.at(1));
        restore("SONDE_TRUST_FILE", m_saved.at(2));
    }

    /// @brief The project library.
    QString projectDir() const { return tmp.filePath(QStringLiteral("a/.sonde/qml")); }
    /// @brief The trust file.
    QString trustFile() const { return tmp.filePath(QStringLiteral("config/sonde/trust.json")); }

    /// @brief Opens template @p templateName with @p extra arguments.
    QJsonObject open(const QString &templateName, const QJsonObject &extra = { })
    {
        QJsonObject args = extra;
        args.insert(QStringLiteral("template"), templateName);
        return call(QStringLiteral("ui_open"), args);
    }

    /// @brief Opens QML text with @p extra arguments.
    QJsonObject openQml(const QString &qml, const QJsonObject &extra = { })
    {
        QJsonObject args = extra;
        args.insert(QStringLiteral("qml"), qml);
        return call(QStringLiteral("ui_open"), args);
    }

    /// @brief The window an ui_open result names.
    static QQuickWindow *windowOf(const QJsonObject &result)
    {
        const QString id = result.value(QStringLiteral("structuredContent"))
                                   .toObject()
                                   .value(QStringLiteral("window"))
                                   .toString();
        return qobject_cast<QQuickWindow *>(ObjectTree::find(id).value_or(nullptr));
    }

    /// @brief Property @p name of @p object, with JavaScript values made plain.
    static QVariant read(const QObject *object, const char *name)
    {
        const QVariant v = object ? object->property(name) : QVariant();
        return v.canConvert<QJSValue>() ? v.value<QJSValue>().toVariant() : v;
    }

    /// @brief The text of the object called @p objectName in @p window.
    static QString textOf(QQuickWindow *window, const char *objectName)
    {
        const QObject *o =
                window ? window->findChild<QObject *>(QString::fromLatin1(objectName)) : nullptr;
        return o ? o->property("text").toString() : QString();
    }

    /// @brief The warnings the instruments' QML logged, for failure messages.
    std::string qmlWarnings()
    {
        return text(QStringLiteral("event_read"),
                    { { QStringLiteral("contains"), QStringLiteral("qrc:/") },
                      { QStringLiteral("limit"), 20 } })
                .toStdString();
    }

    /// @brief Writes @p text to @p path, as an agent with a shell would.
    static void writeFile(const QString &path, const QString &text)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text.toUtf8());
    }

    QTemporaryDir tmp; ///< Holds the project library and the configuration directory.

private:
    /// @brief Sets @p name back to @p value (unset if it was empty).
    static void restore(const char *name, const QByteArray &value)
    {
        if (value.isEmpty()) {
            qunsetenv(name);
        } else {
            qputenv(name, value);
        }
    }

    QList<QByteArray> m_saved; ///< The environment before the test.
};

/// @brief Whether tool result @p r is an error.
bool isError(const QJsonObject &r)
{
    return r.value(QStringLiteral("isError")).toBool();
}

/// @brief A source of events for the timeline.
class NetSource : public EventSource
{
public:
    NetSource() : EventSource(QStringLiteral("net"), QStringLiteral("test events")) { }
};

} // namespace

// --- Sonde's own library -----------------------------------------------------------------

TEST_F(InstrumentTest, SondesLibraryIsListedAndNeedsNoTrust)
{
    const QJsonObject listing = call(QStringLiteral("ui_template_list"));
    for (const char *instrument : { "strip-chart", "timeline", "inspector", "model-table" }) {
        const QJsonObject entry = templateEntry(listing, QLatin1String(instrument));
        EXPECT_EQ(entry.value(QStringLiteral("library")).toString(), QStringLiteral("sonde"))
                << instrument;
        EXPECT_TRUE(entry.value(QStringLiteral("compiledIn")).toBool()) << instrument;
    }
    const QJsonArray params = templateEntry(listing, QStringLiteral("strip-chart"))
                                      .value(QStringLiteral("params"))
                                      .toArray();
    ASSERT_FALSE(params.isEmpty());
    EXPECT_EQ(params.at(0).toObject().value(QStringLiteral("name")).toString(),
              QStringLiteral("series"));
    EXPECT_EQ(params.at(0).toObject().value(QStringLiteral("default")),
              QJsonValue(QJsonArray{ QStringLiteral("target.value") }));
    EXPECT_TRUE(listing.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("compiledLibraries"))
                        .toArray()
                        .contains(QStringLiteral("sonde")));

    const QJsonObject r =
            open(QStringLiteral("strip-chart"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("target"), QStringLiteral("slider") } } } });
    ASSERT_FALSE(isError(r)) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Template: strip-chart (sonde library")));
    EXPECT_FALSE(QFileInfo::exists(trustFile())) << "a compiled-in template was trusted on disk";
}

TEST_F(InstrumentTest, SondesLibraryIsReadOnly)
{
    const QJsonObject saved = call(QStringLiteral("ui_template_save"),
                                   { { QStringLiteral("name"), QStringLiteral("mine") },
                                     { QStringLiteral("library"), QStringLiteral("sonde") },
                                     { QStringLiteral("qml"), QStringLiteral("x") } });
    ASSERT_TRUE(isError(saved));
    EXPECT_TRUE(resultText(saved).contains(QStringLiteral("read-only")))
            << resultText(saved).toStdString();
    const QJsonObject deleted = call(QStringLiteral("ui_template_delete"),
                                     { { QStringLiteral("name"), QStringLiteral("timeline") },
                                       { QStringLiteral("library"), QStringLiteral("sonde") } });
    ASSERT_TRUE(isError(deleted));
    EXPECT_TRUE(resultText(deleted).contains(QStringLiteral("read-only")));

    // Its source can be read, to copy it.
    const QJsonObject source = call(QStringLiteral("ui_template_list"),
                                    { { QStringLiteral("name"), QStringLiteral("timeline") } });
    ASSERT_FALSE(isError(source)) << resultText(source).toStdString();
    EXPECT_TRUE(resultText(source).contains(QStringLiteral("// sonde-template")));
}

TEST_F(InstrumentTest, AProjectTemplateHidesSondesOfTheSameName)
{
    const QJsonObject saved =
            call(QStringLiteral("ui_template_save"),
                 { { QStringLiteral("name"), QStringLiteral("timeline") },
                   { QStringLiteral("qml"),
                     QStringLiteral("// sonde-template\n// description: Mine.\nimport QtQuick\n"
                                    "Window { width: 100; height: 40; Text { objectName: 'mine'; "
                                    "text: 'mine' } }\n") } });
    ASSERT_FALSE(isError(saved)) << resultText(saved).toStdString();
    EXPECT_TRUE(templateEntry(call(QStringLiteral("ui_template_list")), QStringLiteral("timeline"),
                              QStringLiteral("sonde"))
                        .value(QStringLiteral("hidden"))
                        .toBool());
    const QJsonObject r = open(QStringLiteral("timeline"));
    ASSERT_FALSE(isError(r)) << resultText(r).toStdString();
    EXPECT_EQ(textOf(windowOf(r), "mine"), QStringLiteral("mine"));
}

// --- Settings -----------------------------------------------------------------------------

TEST_F(InstrumentTest, SettingsAreCheckedAndGivenToTheWindow)
{
    const QJsonObject saved = call(
            QStringLiteral("ui_template_save"),
            { { QStringLiteral("name"), QStringLiteral("greeter") },
              { QStringLiteral("qml"),
                QStringLiteral("// sonde-template\n// description: Greets.\n"
                               "// param: who = \"world\"  whom to greet\n"
                               "// param: times = 1  how often\n"
                               "// param: tags = [\"a\", \"b//c\"]  a list with // inside\n"
                               "import QtQuick\nWindow { width: 200; height: 40\n"
                               "  Text { objectName: 'out'; text: sonde.params.who + ' x' + "
                               "sonde.params.times + ' ' + sonde.params.tags.join('|') } }\n") } });
    ASSERT_FALSE(isError(saved)) << resultText(saved).toStdString();
    const QJsonArray params =
            templateEntry(call(QStringLiteral("ui_template_list")), QStringLiteral("greeter"))
                    .value(QStringLiteral("params"))
                    .toArray();
    ASSERT_EQ(params.size(), 3);
    EXPECT_EQ(params.at(0).toObject(),
              (QJsonObject{ { QStringLiteral("name"), QStringLiteral("who") },
                            { QStringLiteral("default"), QStringLiteral("world") },
                            { QStringLiteral("description"), QStringLiteral("whom to greet") } }));
    EXPECT_EQ(params.at(1).toObject(),
              (QJsonObject{ { QStringLiteral("name"), QStringLiteral("times") },
                            { QStringLiteral("default"), 1 },
                            { QStringLiteral("description"), QStringLiteral("how often") } }));

    QQuickWindow *w = windowOf(open(QStringLiteral("greeter")));
    EXPECT_EQ(textOf(w, "out"), QStringLiteral("world x1 a|b//c"));
    w = windowOf(open(QStringLiteral("greeter"),
                      { { QStringLiteral("params"),
                          QJsonObject{ { QStringLiteral("who"), QStringLiteral("Ada") } } } }));
    EXPECT_EQ(textOf(w, "out"), QStringLiteral("Ada x1 a|b//c"));

    const QJsonObject unknown =
            open(QStringLiteral("greeter"),
                 { { QStringLiteral("params"), QJsonObject{ { QStringLiteral("whom"), 1 } } } });
    ASSERT_TRUE(isError(unknown));
    EXPECT_TRUE(resultText(unknown).contains(
            QStringLiteral("no such setting (there are: who, times, tags)")))
            << resultText(unknown).toStdString();
    const QJsonObject wrongType =
            open(QStringLiteral("greeter"),
                 { { QStringLiteral("params"),
                     QJsonObject{ { QStringLiteral("times"), QStringLiteral("2") } } } });
    ASSERT_TRUE(isError(wrongType));
    EXPECT_TRUE(resultText(wrongType).contains(
            QStringLiteral("params.times must be like its default, 1")))
            << resultText(wrongType).toStdString();
}

TEST_F(InstrumentTest, AWindowHasItsOwnSettingsAndObjects)
{
    const QString qml = QStringLiteral("import QtQuick\nWindow { width: 200; height: 40\n"
                                       "  Text { objectName: 'out'; text: sonde.params.label + ':' "
                                       "+ sonde.objects.s.value } }\n");
    slider->setValue(7);
    QQuickWindow *first = windowOf(
            openQml(qml,
                    { { QStringLiteral("params"),
                        QJsonObject{ { QStringLiteral("label"), QStringLiteral("one") } } },
                      { QStringLiteral("objects"),
                        QJsonObject{ { QStringLiteral("s"), QStringLiteral("slider") } } } }));
    QQuickWindow *second = windowOf(
            openQml(qml,
                    { { QStringLiteral("params"),
                        QJsonObject{ { QStringLiteral("label"), QStringLiteral("two") } } },
                      { QStringLiteral("objects"),
                        QJsonObject{ { QStringLiteral("s"), QStringLiteral("slider") } } } }));
    EXPECT_EQ(textOf(first, "out"), QStringLiteral("one:7"));
    EXPECT_EQ(textOf(second, "out"), QStringLiteral("two:7"));
}

TEST_F(InstrumentTest, TheSondeObjectDescribesReadsAndRemembers)
{
    auto *net = new NetSource;
    server.addEventSource(net);
    net->emitEvent(LogLevel::Info, QStringLiteral("earlier"));
    button->setText(QStringLiteral("Go"));
    QQuickWindow *w = windowOf(openQml(
            QStringLiteral(
                    "import QtQuick\nWindow { width: 300; height: 60\n"
                    "  property var d: sonde.describe(sonde.objects.b)\n"
                    "  property var r: sonde.read(sonde.objects.b, ['text', 'checkable', 'nope'])\n"
                    "  property var e: sonde.recentEvents(60).filter(x => x.source === 'net')\n"
                    "  property string boolVisualiser: sonde.visualiser('bool')\n"
                    "  property string noVisualiser: sonde.visualiser('QList<int>')\n"
                    "  property bool viewModel: sonde.model(sonde.objects.l) !== null\n}\n"),
            { { QStringLiteral("objects"),
                QJsonObject{ { QStringLiteral("b"), QStringLiteral("button") },
                             { QStringLiteral("l"), QStringLiteral("list") } } } }));
    ASSERT_NE(w, nullptr);
    const QVariantMap d = read(w, "d").toMap();
    EXPECT_EQ(d.value(QStringLiteral("className")).toString(), QStringLiteral("QPushButton"));
    const QVariantList classes = d.value(QStringLiteral("classes")).toList();
    ASSERT_GE(classes.size(), 3);
    EXPECT_EQ(classes.at(0).toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("QPushButton"));
    EXPECT_EQ(classes.at(1).toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("QAbstractButton"));

    const QVariantMap r = read(w, "r").toMap();
    EXPECT_EQ(r.value(QStringLiteral("text")).toMap().value(QStringLiteral("text")).toString(),
              QStringLiteral("\"Go\""));
    EXPECT_EQ(r.value(QStringLiteral("checkable"))
                      .toMap()
                      .value(QStringLiteral("typeName"))
                      .toString(),
              QStringLiteral("bool"));
    EXPECT_FALSE(r.contains(QStringLiteral("nope")));

    const QVariantList e = read(w, "e").toList();
    ASSERT_EQ(e.size(), 1);
    EXPECT_EQ(e.at(0).toMap().value(QStringLiteral("message")).toString(),
              QStringLiteral("earlier"));

    EXPECT_EQ(read(w, "boolVisualiser").toString(),
              QStringLiteral("qrc:/sonde/instruments/components/values/bool.qml"));
    EXPECT_TRUE(read(w, "noVisualiser").toString().isEmpty());
    EXPECT_TRUE(read(w, "viewModel").toBool());
}

TEST_F(InstrumentTest, AModelTheSondeObjectGivesIsNeverTheGarbageCollectors)
{
    // A model without a parent, owned by the application: QML would take one a
    // method returns as its own, and delete it once nothing refers to it.
    auto *view = new QListView(form.get());
    view->setObjectName(QStringLiteral("bareView"));
    const QPointer<QStringListModel> model = new QStringListModel({ QStringLiteral("a") });
    view->setModel(model);
    QQuickWindow *w = windowOf(
            openQml(QStringLiteral("import QtQuick\nWindow { width: 100; height: 40\n"
                                   "  property int rows: sonde.model(sonde.objects.v).rowCount()\n"
                                   "  Component.onCompleted: gc()\n}\n"),
                    { { QStringLiteral("objects"),
                        QJsonObject{ { QStringLiteral("v"), QStringLiteral("bareView") } } } }));
    ASSERT_NE(w, nullptr);
    EXPECT_EQ(read(w, "rows").toInt(), 1);
    qmlEngine(w)->collectGarbage();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(model) << "the garbage collector deleted the application's model";
    delete view;
    delete model;
}

TEST_F(InstrumentTest, AnObjectDeletedWhileItsWindowIsOpenBecomesNull)
{
    auto *doomed = new QObject(form.get());
    doomed->setObjectName(QStringLiteral("doomed"));
    QQuickWindow *w = windowOf(
            openQml(QStringLiteral("import QtQuick\nWindow { width: 100; height: 40\n"
                                   "  function nameOf() { const o = sonde.objects.d;"
                                   " return o ? o.objectName : 'none' }\n"
                                   "  property bool bound: sonde.objects.d !== null\n}\n"),
                    { { QStringLiteral("objects"),
                        QJsonObject{ { QStringLiteral("d"), QStringLiteral("doomed") } } } }));
    ASSERT_NE(w, nullptr);
    EXPECT_TRUE(read(w, "bound").toBool());
    delete doomed;
    QVariant named;
    ASSERT_TRUE(QMetaObject::invokeMethod(w, "nameOf", Q_RETURN_ARG(QVariant, named)));
    EXPECT_EQ(named.toString(), QStringLiteral("none"));
    EXPECT_FALSE(read(w, "bound").toBool());
}

TEST_F(InstrumentTest, AProjectVisualiserIsUsedOnlyOnceTrusted)
{
    const QString visualiser = QStringLiteral(
            "import QtQuick\nText { required property var value\n"
            "required property string typeName\nproperty var previous\ntext: 'mine' }\n");
    const QString qml = QStringLiteral("import QtQuick\nWindow { width: 100; height: 40\n"
                                       "  property string v: sonde.visualiser('bool') }\n");
    // Written directly, it isn't trusted, and is passed over for Sonde's own.
    writeFile(projectDir() + QStringLiteral("/components/values/bool.qml"), visualiser);
    EXPECT_EQ(read(windowOf(openQml(qml)), "v").toString(),
              QStringLiteral("qrc:/sonde/instruments/components/values/bool.qml"));
    // Saved through the tool, it is trusted here, and comes first.
    const QJsonObject saved = call(QStringLiteral("ui_template_save"),
                                   { { QStringLiteral("name"), QStringLiteral("values/bool") },
                                     { QStringLiteral("component"), true },
                                     { QStringLiteral("replace"), true },
                                     { QStringLiteral("qml"), visualiser } });
    ASSERT_FALSE(isError(saved)) << resultText(saved).toStdString();
    EXPECT_EQ(QFileInfo(QUrl(read(windowOf(openQml(qml)), "v").toString()).toLocalFile())
                      .canonicalFilePath(),
              QFileInfo(projectDir() + QStringLiteral("/components/values/bool.qml"))
                      .canonicalFilePath());
    const QJsonObject bool_ =
            templateEntry(call(QStringLiteral("ui_template_list")), QStringLiteral("values/bool"));
    EXPECT_EQ(bool_.value(QStringLiteral("library")).toString(), QStringLiteral("project"));
    EXPECT_TRUE(bool_.value(QStringLiteral("trusted")).toBool());
}

// --- The application's own libraries --------------------------------------------------------

TEST_F(InstrumentTest, AnApplicationLibraryIsRegisteredAndUsed)
{
    EXPECT_FALSE(addTemplateLibrary(QStringLiteral("sonde"), QStringLiteral(":/testlib")));
    EXPECT_FALSE(addTemplateLibrary(QStringLiteral("user"), QStringLiteral(":/testlib")));
    EXPECT_FALSE(addTemplateLibrary(QStringLiteral("Bad Name"), QStringLiteral(":/testlib")));
    EXPECT_FALSE(addTemplateLibrary(QStringLiteral("disk"), tmp.path())) << "a directory on disk";
    EXPECT_FALSE(addTemplateLibrary(QStringLiteral("nothing"), QStringLiteral(":/no/such/dir")));
    const auto added = addTemplateLibrary(QStringLiteral("testlib"), QStringLiteral(":/testlib"));
    ASSERT_TRUE(added) << added.error().message.toStdString();
    EXPECT_FALSE(addTemplateLibrary(QStringLiteral("testlib"), QStringLiteral(":/testlib")))
            << "registered twice";

    const QJsonObject listing = call(QStringLiteral("ui_template_list"));
    EXPECT_EQ(listing.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("compiledLibraries"))
                      .toArray(),
              (QJsonArray{ QStringLiteral("testlib"), QStringLiteral("sonde") }));
    EXPECT_TRUE(templateEntry(listing, QStringLiteral("hello"), QStringLiteral("testlib"))
                        .value(QStringLiteral("compiledIn"))
                        .toBool());
    QQuickWindow *w = windowOf(
            open(QStringLiteral("hello"),
                 { { QStringLiteral("params"),
                     QJsonObject{ { QStringLiteral("greeting"), QStringLiteral("hi") } } } }));
    EXPECT_EQ(textOf(w, "greeting"), QStringLiteral("hi")) << "its components are imported too";

    // Its value visualisers come before Sonde's.
    w = windowOf(openQml(QStringLiteral("import QtQuick\nWindow { width: 100; height: 40\n"
                                        "  property string v: sonde.visualiser('QColor') }\n")));
    EXPECT_EQ(read(w, "v").toString(), QStringLiteral("qrc:/testlib/components/values/QColor.qml"));
}

// --- The instruments --------------------------------------------------------------------------

TEST_F(InstrumentTest, StripChartReadsItsSeries)
{
    slider->setValue(10);
    const QJsonObject r = open(QStringLiteral("strip-chart"),
                               { { QStringLiteral("objects"),
                                   QJsonObject{ { QStringLiteral("s"), QStringLiteral("slider") },
                                                { QStringLiteral("f"), QStringLiteral("form") } } },
                                 { QStringLiteral("params"),
                                   QJsonObject{ { QStringLiteral("series"),
                                                  QJsonArray{ QStringLiteral("s.value"),
                                                              QStringLiteral("f.geometry.width"),
                                                              QStringLiteral("x.value") } },
                                                { QStringLiteral("intervalMs"), 20 } } } });
    QQuickWindow *w = windowOf(r);
    ASSERT_NE(w, nullptr) << resultText(r).toStdString();
    slider->setValue(33);
    ASSERT_TRUE(waitUntil([&] {
        const QVariantList latest = read(w, "latest").toList();
        return latest.size() == 3 && latest.at(0).toDouble() == 33.0;
    })) << "the chart never read the new value";
    EXPECT_EQ(read(w, "latest").toList().at(1).toDouble(), form->width());
    EXPECT_TRUE(read(w, "problems")
                        .toStringList()
                        .join(u';')
                        .contains(QStringLiteral("no object 'x'")));
}

TEST_F(InstrumentTest, InspectorFlashesWhatChanged)
{
    const QJsonObject r = open(
            QStringLiteral("inspector"),
            { { QStringLiteral("objects"),
                QJsonObject{ { QStringLiteral("target"), QStringLiteral("button") } } },
              { QStringLiteral("params"), QJsonObject{ { QStringLiteral("intervalMs"), 20 } } } });
    QQuickWindow *w = windowOf(r);
    ASSERT_NE(w, nullptr) << resultText(r).toStdString();
    ASSERT_TRUE(waitUntil([&] { return read(w, "readings").toInt() > 1; }))
            << "readings: " << read(w, "readings").toInt() << "\n"
            << qmlWarnings();
    const int before = read(w, "readings").toInt();
    button->setText(QStringLiteral("Changed"));
    ASSERT_TRUE(waitUntil([&] {
        return read(w, "changeCounts").toMap().value(QStringLiteral("QAbstractButton.text")).toInt()
                == 1;
    })) << "the change of text wasn't counted; readings "
        << before << " -> " << read(w, "readings").toInt() << ", counts "
        << QJsonDocument(QJsonObject::fromVariantMap(read(w, "changeCounts").toMap()))
                    .toJson()
                    .toStdString()
        << qmlWarnings();
}

TEST_F(InstrumentTest, InspectorShowsTheNamedProperties)
{
    const QJsonObject r = open(
            QStringLiteral("inspector"),
            { { QStringLiteral("objects"),
                QJsonObject{ { QStringLiteral("target"), QStringLiteral("button") },
                             { QStringLiteral("s"), QStringLiteral("slider") } } },
              { QStringLiteral("params"),
                QJsonObject{ { QStringLiteral("properties"),
                               QJsonArray{ QStringLiteral("text"), QStringLiteral("s.value") } },
                             { QStringLiteral("intervalMs"), 20 } } } });
    QQuickWindow *w = windowOf(r);
    ASSERT_NE(w, nullptr) << resultText(r).toStdString();
    ASSERT_TRUE(waitUntil([&] { return read(w, "readings").toInt() > 1; }));
    slider->setValue(slider->value() + 5);
    ASSERT_TRUE(waitUntil([&] {
        return read(w, "changeCounts").toMap().value(QStringLiteral("s.value")).toInt() == 1;
    }));
}

TEST_F(InstrumentTest, TimelineStartsWithTheRecentPastAndFollows)
{
    auto *net = new NetSource;
    server.addEventSource(net);
    net->emitEvent(LogLevel::Info, QStringLiteral("before"));
    net->emitEvent(LogLevel::Debug, QStringLiteral("quiet"));
    const QJsonObject r = open(
            QStringLiteral("timeline"),
            { { QStringLiteral("params"),
                QJsonObject{ { QStringLiteral("sources"), QJsonArray{ QStringLiteral("net") } },
                             { QStringLiteral("minLevel"), QStringLiteral("info") } } } });
    QQuickWindow *w = windowOf(r);
    ASSERT_NE(w, nullptr) << resultText(r).toStdString();
    EXPECT_EQ(read(w, "eventCount").toInt(), 1) << "the earlier info event, not the debug one";
    EXPECT_EQ(read(w, "lanes").toStringList(), QStringList{ QStringLiteral("net") });
    net->emitEvent(LogLevel::Warning, QStringLiteral("after"));
    EXPECT_TRUE(waitUntil([&] { return read(w, "eventCount").toInt() == 2; }));
}

TEST_F(InstrumentTest, ModelTableShowsAViewsModelLive)
{
    const QJsonObject r =
            open(QStringLiteral("model-table"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("model"), QStringLiteral("list") } } } });
    QQuickWindow *w = windowOf(r);
    ASSERT_NE(w, nullptr) << resultText(r).toStdString();
    EXPECT_TRUE(waitUntil([&] { return read(w, "rows").toInt() == list->count(); }));
    list->addItem(QStringLiteral("one more"));
    EXPECT_TRUE(waitUntil([&] { return read(w, "rows").toInt() == list->count(); }));
    EXPECT_FALSE(w->grabWindow().isNull());
}
