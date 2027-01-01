// object_tree / object_inspect / object_set / object_invoke.

#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>

#include "eventfilters_p.h"
#include "keptvalues_p.h"
#include "testobject.h"
#include "testsupport.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProperty>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Fixture with introspection tools and a TestObject tree under the application.
class IntrospectionTest : public ::testing::Test
{
protected:
    /// @brief Installs the tools and builds the tree.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("introspect"));
        installIntrospectionTools(server);
        ASSERT_TRUE(server.listenLocal(name));
        root = new TestObject(QCoreApplication::instance(), QStringLiteral("iroot"));
        target = new TestObject(root, QStringLiteral("target"));
        target->m_text = QStringLiteral("hello");
        hidden = new TestObject(root, QStringLiteral("hiddenOne"));
        hidden->m_visible = false;
        new TestObject(hidden, QStringLiteral("underHidden"));
        for (int i = 0; i < 5; ++i)
            new QObject(target);
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Deletes the tree.
    void TearDown() override { delete root; }

    /// @brief Calls a tool and returns its text.
    QString text(const QString &tool, const QJsonObject &args)
    {
        return client->callToolText(tool, args);
    }
    /// @brief Calls a tool and reports whether it failed.
    bool fails(const QString &tool, const QJsonObject &args)
    {
        return client->callTool(tool, args).value(QStringLiteral("isError")).toBool();
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
    TestObject *root = nullptr; ///< "iroot", child of the application.
    TestObject *target = nullptr; ///< "target", with five plain QObject children.
    TestObject *hidden = nullptr; ///< "hiddenOne", visible=false, with child "underHidden".
    std::unique_ptr<LocalClient> client; ///< Initialized client.
};

} // namespace

TEST_F(IntrospectionTest, InstructionsAndTools)
{
    EXPECT_TRUE(server.instructions().contains(QStringLiteral("object_tree")));
    for (const char *t : { "object_tree", "object_inspect", "object_set", "object_invoke" })
        EXPECT_TRUE(server.hasTool(QString::fromLatin1(t))) << t;
}

TEST_F(IntrospectionTest, HiddenSubtreesAreNamedAndSearchedByClass)
{
    // The note says what was left out.
    const QString tree = text(QStringLiteral("object_tree"),
                              { { QStringLiteral("root"), QStringLiteral("iroot") } });
    EXPECT_TRUE(tree.contains(QStringLiteral("hidden subtree(s) omitted: ")
                              + ObjectTree::idFor(hidden)))
            << tree.toStdString();
    EXPECT_TRUE(tree.contains(QStringLiteral("1 object(s)"))) << tree.toStdString();

    // A class search looks inside hidden subtrees, unless told not to.
    const QJsonObject search{ { QStringLiteral("root"), QStringLiteral("iroot") },
                              { QStringLiteral("className"),
                                QStringLiteral("SondeTest::TestObject") } };
    EXPECT_TRUE(
            text(QStringLiteral("object_tree"), search).contains(QStringLiteral("#underHidden")));
    QJsonObject visibleOnly = search;
    visibleOnly.insert(QStringLiteral("visibleOnly"), true);
    EXPECT_FALSE(text(QStringLiteral("object_tree"), visibleOnly)
                         .contains(QStringLiteral("#underHidden")));
}

TEST_F(IntrospectionTest, ObjectsHeldByPropertiesAreFoundById)
{
    // A parentless model, a property of a tree object, as an application's
    // controller holds it (design 0042); its own helper, two hops away, in a list.
    TestObject model(nullptr, QStringLiteral("model"));
    model.m_text = QStringLiteral("the model");
    TestObject helper(nullptr, QStringLiteral("helper"));
    model.m_anything = QVariant::fromValue(QObjectList{ &helper });
    target->m_buddy = &model;
    const QJsonObject inspectTarget{ { QStringLiteral("object"), QStringLiteral("target") } };
    const QString modelId = ObjectTree::idFor(&model);
    ASSERT_TRUE(text(QStringLiteral("object_inspect"), inspectTarget).contains(modelId));

    const QString inspected =
            text(QStringLiteral("object_inspect"), { { QStringLiteral("object"), modelId } });
    EXPECT_TRUE(inspected.contains(QStringLiteral("the model"))) << inspected.toStdString();
    EXPECT_EQ(ObjectTree::find(ObjectTree::idFor(&helper)), &helper);

    // An object no property holds is still refused, even though it is alive.
    const TestObject unrelated;
    EXPECT_TRUE(fails(QStringLiteral("object_inspect"),
                      { { QStringLiteral("object"), ObjectTree::idFor(&unrelated) } }));
    target->m_buddy = nullptr;
    EXPECT_TRUE(fails(QStringLiteral("object_inspect"), { { QStringLiteral("object"), modelId } }));
}

TEST_F(IntrospectionTest, HiddenSubtreesBeyondTheListAreCounted)
{
    for (int i = 0; i < 10; ++i)
        (new TestObject(root, QStringLiteral("hidden%1").arg(i)))->m_visible = false;
    const QString tree = text(QStringLiteral("object_tree"),
                              { { QStringLiteral("root"), QStringLiteral("iroot") } });
    EXPECT_TRUE(tree.contains(QStringLiteral("11 hidden subtree(s)"))) << tree.toStdString();
    EXPECT_TRUE(tree.contains(QStringLiteral("3 more"))) << tree.toStdString();
}

TEST_F(IntrospectionTest, ClassSearchDepthCountsOnlyMatches)
{
    // A match twenty plain QObjects down, as deep as a QML item often is.
    QObject *parent = root;
    for (int i = 0; i < 20; ++i)
        parent = new QObject(parent);
    new TestObject(parent, QStringLiteral("deepMatch"));
    const QString t =
            text(QStringLiteral("object_tree"),
                 { { QStringLiteral("root"), QStringLiteral("iroot") },
                   { QStringLiteral("className"), QStringLiteral("SondeTest::TestObject") } });
    EXPECT_TRUE(t.contains(QStringLiteral("#deepMatch"))) << t.toStdString();
    // Without className the default depth still applies.
    EXPECT_FALSE(text(QStringLiteral("object_tree"),
                      { { QStringLiteral("root"), QStringLiteral("iroot") } })
                         .contains(QStringLiteral("#deepMatch")));
}

TEST_F(IntrospectionTest, Tree)
{
    QString t = text(QStringLiteral("object_tree"), { });
    EXPECT_TRUE(t.contains(QStringLiteral("#iroot")));
    EXPECT_TRUE(t.contains(QStringLiteral("hidden subtree")));
    EXPECT_FALSE(t.contains(QStringLiteral("underHidden")));

    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("root"), QStringLiteral("iroot") },
               { QStringLiteral("visibleOnly"), false } });
    EXPECT_TRUE(t.contains(QStringLiteral("  ") + QStringLiteral("@")));
    EXPECT_TRUE(t.contains(QStringLiteral("underHidden")));

    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("root"), QStringLiteral("iroot") },
               { QStringLiteral("depth"), 1 } });
    EXPECT_TRUE(t.contains(QStringLiteral("[+5 children]")));

    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("root"), QStringLiteral("iroot") },
               { QStringLiteral("maxNodes"), 2 } });
    EXPECT_TRUE(t.contains(QStringLiteral("truncated at 2")));

    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("root"), QStringLiteral("iroot") },
               { QStringLiteral("className"), QStringLiteral("SondeTest::TestObject") },
               { QStringLiteral("depth"), 0 } });
    EXPECT_EQ(t.count(QLatin1Char('\n')), 0); // only iroot itself

    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("root"), QStringLiteral("iroot") },
               { QStringLiteral("className"), QStringLiteral("SondeTest::TestObject") } });
    EXPECT_FALSE(t.contains(QStringLiteral(" QObject")));
    EXPECT_TRUE(t.contains(QStringLiteral("#target")));

    // A class without its namespace (Konsole's TerminalDisplay): say which names exist.
    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("root"), QStringLiteral("iroot") },
               { QStringLiteral("className"), QStringLiteral("TestObject") } });
    EXPECT_EQ(t,
              QStringLiteral("No object of class 'TestObject'. A class name needs its namespace: "
                             "SondeTest::TestObject"));
    t = text(QStringLiteral("object_tree"),
             { { QStringLiteral("className"), QStringLiteral("Nope") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("No object of class 'Nope'"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("namespace")));

    EXPECT_TRUE(fails(QStringLiteral("object_tree"),
                      { { QStringLiteral("root"), QStringLiteral("nothing-here") } }));
}

TEST_F(IntrospectionTest, Inspect)
{
    target->setProperty("dyn", 5);
    target->setProperty("_q_hidden", 1);
    target->m_text = QString(300, QLatin1Char('z'));
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("target") } });
    EXPECT_TRUE(t.contains(QStringLiteral("inherits: SondeTest::TestObject > QObject")));
    EXPECT_TRUE(t.contains(QStringLiteral("parent: ")));
    EXPECT_TRUE(t.contains(QStringLiteral("children: 5")));
    EXPECT_TRUE(t.contains(QStringLiteral("number: int = 0")));
    EXPECT_TRUE(t.contains(QStringLiteral("readOnly: int = 42 (read-only)")));
    EXPECT_TRUE(t.contains(QStringLiteral("mode: SondeTest::TestObject::Mode = \"Idle\"")));
    EXPECT_TRUE(t.contains(QStringLiteral("dyn (dynamic) = 5")));
    EXPECT_FALSE(t.contains(QStringLiteral("_q_hidden")));
    EXPECT_TRUE(t.contains(QStringLiteral("...")));
    EXPECT_TRUE(t.contains(QStringLiteral("signals:")));
    EXPECT_TRUE(t.contains(QStringLiteral("void poked()")));
    EXPECT_TRUE(t.contains(QStringLiteral("slots:")));
    EXPECT_TRUE(t.contains(QStringLiteral("invokables:")));
    EXPECT_TRUE(t.contains(QStringLiteral("int add(int a, int b)")));

    const QString noMethods = text(QStringLiteral("object_inspect"),
                                   { { QStringLiteral("object"), QStringLiteral("iroot") },
                                     { QStringLiteral("methods"), false } });
    EXPECT_FALSE(noMethods.contains(QStringLiteral("signals:")));
    EXPECT_TRUE(fails(QStringLiteral("object_inspect"),
                      { { QStringLiteral("object"), QStringLiteral("nothing-here") } }));
}

namespace {

/// @brief The request _meta that asks for structured content (design 0071).
QJsonObject structuredMeta()
{
    return { { QStringLiteral("sonde/structured"), true } };
}

/// @brief The entry named @p name in a structured inspect's properties, or an empty object.
QJsonObject propertyNamed(const QJsonObject &structure, const QString &name)
{
    const QJsonArray properties = structure.value(QStringLiteral("properties")).toArray();
    for (const auto &p : properties) {
        if (p.toObject().value(QStringLiteral("name")).toString() == name)
            return p.toObject();
    }
    return { };
}

} // namespace

TEST_F(IntrospectionTest, InspectAnswersWithStructureWhenTheRequestAsks)
{
    target->setProperty("dyn", 5);
    target->setProperty("_q_hidden", 1);
    target->m_point = QPoint(3, 4);
    target->m_mode = TestObject::Busy;
    const QJsonObject r = client->callToolWithMeta(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("target") } }, structuredMeta());
    const QJsonObject s = r.value(QStringLiteral("structuredContent")).toObject();
    ASSERT_FALSE(s.isEmpty()) << QJsonDocument(r).toJson().toStdString();
    EXPECT_EQ(s.value(QStringLiteral("spec")).toString(), ObjectTree::idFor(target));
    EXPECT_EQ(s.value(QStringLiteral("class")).toString(), QStringLiteral("SondeTest::TestObject"));
    EXPECT_EQ(s.value(QStringLiteral("name")).toString(), QStringLiteral("target"));

    EXPECT_EQ(propertyNamed(s, QStringLiteral("number")),
              (QJsonObject{ { QStringLiteral("name"), QStringLiteral("number") },
                            { QStringLiteral("type"), QStringLiteral("int") },
                            { QStringLiteral("class"), QStringLiteral("SondeTest::TestObject") },
                            { QStringLiteral("value"), 0 },
                            { QStringLiteral("writable"), true },
                            { QStringLiteral("dynamic"), false } }));
    EXPECT_EQ(propertyNamed(s, QStringLiteral("objectName")).value(QStringLiteral("class")),
              QStringLiteral("QObject"));
    EXPECT_EQ(propertyNamed(s, QStringLiteral("point")).value(QStringLiteral("value")),
              (QJsonObject{ { QStringLiteral("x"), 3 }, { QStringLiteral("y"), 4 } }));
    EXPECT_EQ(propertyNamed(s, QStringLiteral("mode")).value(QStringLiteral("value")),
              QStringLiteral("Busy"));
    EXPECT_FALSE(propertyNamed(s, QStringLiteral("readOnly"))
                         .value(QStringLiteral("writable"))
                         .toBool(true));
    const QJsonObject dyn = propertyNamed(s, QStringLiteral("dyn"));
    EXPECT_TRUE(dyn.value(QStringLiteral("dynamic")).toBool())
            << QJsonDocument(dyn).toJson().toStdString();
    EXPECT_EQ(dyn.value(QStringLiteral("value")), 5);
    EXPECT_EQ(dyn.value(QStringLiteral("type")), QStringLiteral("int"));
    EXPECT_TRUE(propertyNamed(s, QStringLiteral("_q_hidden")).isEmpty());

    const QJsonObject filtered =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("target") },
                                       { QStringLiteral("filter"), QStringLiteral("NUM") } },
                                     structuredMeta());
    const QJsonArray kept = filtered.value(QStringLiteral("structuredContent"))
                                    .toObject()
                                    .value(QStringLiteral("properties"))
                                    .toArray();
    ASSERT_EQ(kept.size(), 1) << QJsonDocument(filtered).toJson().toStdString();
    EXPECT_EQ(kept.first().toObject().value(QStringLiteral("name")), QStringLiteral("number"));
}

TEST_F(IntrospectionTest, InspectAnswersWithTextUnlessTheRequestAsks)
{
    const QJsonObject r =
            client->callTool(QStringLiteral("object_inspect"),
                             { { QStringLiteral("object"), QStringLiteral("target") } });
    EXPECT_FALSE(r.contains(QStringLiteral("structuredContent")));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("number: int = 0")));

    const QJsonObject other =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("target") } },
                                     { { QStringLiteral("sonde/structured"), false } });
    EXPECT_FALSE(other.contains(QStringLiteral("structuredContent")));

    const QJsonObject missing = client->callToolWithMeta(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("nothing-here") } }, structuredMeta());
    EXPECT_TRUE(missing.value(QStringLiteral("isError")).toBool());
}

TEST_F(IntrospectionTest, InspectFilterKeepsOnlyMatchingNames)
{
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("target") },
                             { QStringLiteral("filter"), QStringLiteral("NUM") } });
    EXPECT_TRUE(t.contains(QStringLiteral("inherits: SondeTest::TestObject"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("number: int = 0"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("readOnly"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("void poked()"))) << t.toStdString();

    const QString methods = text(QStringLiteral("object_inspect"),
                                 { { QStringLiteral("object"), QStringLiteral("target") },
                                   { QStringLiteral("filter"), QStringLiteral("poke") } });
    EXPECT_TRUE(methods.contains(QStringLiteral("void poked()"))) << methods.toStdString();
    EXPECT_FALSE(methods.contains(QStringLiteral("properties:"))) << methods.toStdString();

    const QString none = text(QStringLiteral("object_inspect"),
                              { { QStringLiteral("object"), QStringLiteral("target") },
                                { QStringLiteral("filter"), QStringLiteral("zzz") } });
    EXPECT_TRUE(none.contains(QStringLiteral("No property or method name contains 'zzz'")))
            << none.toStdString();
}

TEST_F(IntrospectionTest, AMatchNoteGoesIntoAStructuredResultsMessage)
{
    // Design 0040: a tool with structured content gets its match notes in `$message`.
    ToolDefinition def;
    def.name = QStringLiteral("probe");
    server.addTool(def, [](const QJsonObject &args) {
        const auto found = ObjectTree::find(args.value(QStringLiteral("object")).toString());
        return ToolResult::structured(
                { { QStringLiteral("found"), found ? ObjectTree::idFor(*found) : QString() } });
    });
    const QJsonObject result = client->callTool(
            QStringLiteral("probe"),
            { { QStringLiteral("object"), QStringLiteral("iroot/SondeTest::TestObject") } });
    EXPECT_EQ(result.value(QStringLiteral("content")).toArray().size(), 1);
    const QJsonObject structured = result.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(structured.value(QStringLiteral("found")).toString(), ObjectTree::idFor(target));
    EXPECT_TRUE(structured.value(QStringLiteral("$message"))
                        .toString()
                        .startsWith(QStringLiteral("Note: 'SondeTest::TestObject' matched 3")))
            << resultText(result).toStdString();
}

TEST_F(IntrospectionTest, ASpecMatchingSeveralObjectsAddsANote)
{
    const QJsonObject result = client->callTool(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("iroot/SondeTest::TestObject") },
              { QStringLiteral("methods"), false } });
    const QJsonArray content = result.value(QStringLiteral("content")).toArray();
    ASSERT_EQ(content.size(), 2);
    EXPECT_TRUE(content.at(0)
                        .toObject()
                        .value(QStringLiteral("text"))
                        .toString()
                        .startsWith(ObjectTree::describe(target)));
    // A TestObject's "visible" is its own, so the one under the hidden one counts as shown.
    EXPECT_EQ(content.at(1).toObject().value(QStringLiteral("text")).toString().toStdString(),
              QStringLiteral("Note: 'SondeTest::TestObject' matched 3 objects (1 hidden); used %1, "
                             "the first visible one. Others: %2 (hidden), %3. Give an id or a "
                             "longer spec to pick another.")
                      .arg(ObjectTree::idFor(target), ObjectTree::idFor(hidden),
                           ObjectTree::idFor(hidden->findChild<QObject *>()))
                      .toStdString());

    // One match, no note.
    EXPECT_EQ(client->callTool(QStringLiteral("object_inspect"),
                               { { QStringLiteral("object"), QStringLiteral("#target") } })
                      .value(QStringLiteral("content"))
                      .toArray()
                      .size(),
              1);
}

TEST_F(IntrospectionTest, InspectMarksBindings)
{
    // objectName is BINDABLE: a binding on it is marked, and an assignment breaks it.
    auto *bound = new QObject(target);
    const QProperty<QString> source(QStringLiteral("boundOne"));
    bound->bindableObjectName().setBinding([&source] { return source.value(); });
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("#boundOne") },
                             { QStringLiteral("methods"), false } });
    EXPECT_TRUE(t.contains(QStringLiteral("objectName: QString = \"boundOne\" (bound)")))
            << t.toStdString();

    bound->setObjectName(QStringLiteral("assigned"));
    const QString after = text(QStringLiteral("object_inspect"),
                               { { QStringLiteral("object"), QStringLiteral("#assigned") },
                                 { QStringLiteral("methods"), false } });
    EXPECT_TRUE(after.contains(QStringLiteral("objectName: QString = \"assigned\"")));
    EXPECT_FALSE(after.contains(QStringLiteral("(bound)")));
}

TEST_F(IntrospectionTest, SetProperty)
{
    const auto set = [&](const char *prop, const QJsonValue &v) {
        return client->callTool(QStringLiteral("object_set"),
                                { { QStringLiteral("object"), QStringLiteral("target") },
                                  { QStringLiteral("property"), QString::fromLatin1(prop) },
                                  { QStringLiteral("value"), v } });
    };
    EXPECT_TRUE(resultText(set("number", 7)).endsWith(QStringLiteral(".number = 7")));
    EXPECT_EQ(target->m_number, 7);
    set("mode", QStringLiteral("Busy"));
    EXPECT_EQ(target->m_mode, TestObject::Busy);
    set("rect",
        QJsonObject{ { QStringLiteral("x"), 1 },
                     { QStringLiteral("y"), 2 },
                     { QStringLiteral("width"), 3 },
                     { QStringLiteral("height"), 4 } });
    EXPECT_EQ(target->m_rect, QRect(1, 2, 3, 4));
    set("buddy", QStringLiteral("iroot"));
    EXPECT_EQ(target->m_buddy, root);

    EXPECT_TRUE(set("readOnly", 1).value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(set("mode", QStringLiteral("Sideways")).value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(set("number", QJsonObject()).value(QStringLiteral("isError")).toBool());

    EXPECT_TRUE(resultText(set("brandNew", QStringLiteral("v")))
                        .contains(QStringLiteral("brandNew = \"v\"")));
    EXPECT_EQ(target->property("brandNew").toString(), QStringLiteral("v"));

    EXPECT_TRUE(client->callTool(QStringLiteral("object_set"),
                                 { { QStringLiteral("object"), QStringLiteral("nobody") },
                                   { QStringLiteral("property"), QStringLiteral("x") },
                                   { QStringLiteral("value"), 1 } })
                        .value(QStringLiteral("isError"))
                        .toBool());
}

TEST_F(IntrospectionTest, ATimedInvokeSaysHowLongTheMethodRan)
{
    // Measured around the method, in the application (design 0178): at least the 20 ms it
    // sleeps, and no more than the whole call took, on this machine's clock.
    const auto invoke = [&](bool timed) {
        QJsonObject a{ { QStringLiteral("object"), QStringLiteral("target") },
                       { QStringLiteral("method"), QStringLiteral("sleepFor") },
                       { QStringLiteral("args"), QJsonArray{ 20 } } };
        if (timed)
            a.insert(QStringLiteral("timed"), true);
        return client->callTool(QStringLiteral("object_invoke"), a);
    };
    QElapsedTimer whole;
    whole.start();
    const QJsonObject timed = invoke(true);
    const double wholeMs = static_cast<double>(whole.nsecsElapsed()) / 1e6;
    const double ms = timed.value(QStringLiteral("structuredContent"))
                              .toObject()
                              .value(QStringLiteral("durationMs"))
                              .toDouble(-1);
    EXPECT_GE(ms, 20.0) << resultText(timed).toStdString();
    EXPECT_LE(ms, wholeMs) << resultText(timed).toStdString();
    const QString message = timed.value(QStringLiteral("structuredContent"))
                                    .toObject()
                                    .value(QStringLiteral("$message"))
                                    .toString();
    EXPECT_EQ(message, QStringLiteral("Invoked sleepFor(int) -> 20 in %1 ms").arg(ms, 0, 'f', 1));

    // Untimed, the reply says nothing of time: its value alone (design 0180).
    const QJsonObject untimed = invoke(false);
    EXPECT_EQ(resultText(untimed), QStringLiteral("Invoked sleepFor(int) -> 20"));
    EXPECT_FALSE(untimed.value(QStringLiteral("structuredContent"))
                         .toObject()
                         .contains(QStringLiteral("durationMs")));
}

TEST_F(IntrospectionTest, AnInvokedMethodsValueIsData)
{
    // The value as JSON in the structured content, for a script (design 0180); the text shows
    // it while it is short.
    const auto invoke = [&](const char *method, const QJsonArray &args = { }) {
        QJsonObject a{ { QStringLiteral("object"), QStringLiteral("target") },
                       { QStringLiteral("method"), QString::fromLatin1(method) } };
        if (!args.isEmpty())
            a.insert(QStringLiteral("args"), args);
        return client->callTool(QStringLiteral("object_invoke"), a);
    };
    const auto valueOf = [](const QJsonObject &r) {
        return r.value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("value"));
    };
    EXPECT_EQ(valueOf(invoke("add", { 2, 3 })), QJsonValue(5));
    EXPECT_EQ(valueOf(invoke("describe", { QStringLiteral("s") })),
              QJsonValue(QStringLiteral("string:s")));
    EXPECT_EQ(valueOf(invoke("origin")).toObject().value(QStringLiteral("x")), QJsonValue(1));
    // A method that returns nothing has no value, and no structured content.
    EXPECT_FALSE(invoke("poke").contains(QStringLiteral("structuredContent")));

    // A long value is only in the field; the text says where.
    const QString longText(300, u'k');
    const QJsonObject r = invoke("describe", { longText });
    EXPECT_EQ(valueOf(r), QJsonValue(QStringLiteral("string:") + longText));
    const QString message = r.value(QStringLiteral("structuredContent"))
                                    .toObject()
                                    .value(QStringLiteral("$message"))
                                    .toString();
    EXPECT_EQ(message,
              QStringLiteral("Invoked describe(QString) -> 309 characters of JSON, in value"));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("\"value\"")));
}

TEST_F(IntrospectionTest, Invoke)
{
    const auto invoke = [&](const char *method, const QJsonArray &args = { }) {
        QJsonObject a{ { QStringLiteral("object"), QStringLiteral("target") },
                       { QStringLiteral("method"), QString::fromLatin1(method) } };
        if (!args.isEmpty())
            a.insert(QStringLiteral("args"), args);
        return client->callTool(QStringLiteral("object_invoke"), a);
    };
    EXPECT_TRUE(resultText(invoke("poke")).startsWith(QStringLiteral("Invoked poke()")));
    EXPECT_EQ(target->pokes, 1);
    EXPECT_TRUE(resultText(invoke("add", { 2, 3 })).endsWith(QStringLiteral("-> 5")));
    EXPECT_TRUE(resultText(invoke("describe", { QStringLiteral("s") }))
                        .contains(QStringLiteral("\"string:s\"")));
    EXPECT_TRUE(resultText(invoke("origin")).contains(QStringLiteral("\"x\":1")));
    // Gadgets go in as objects, and come back out inside lists and maps.
    EXPECT_TRUE(resultText(invoke("sum",
                                  { QJsonObject{ { QStringLiteral("latitude"), 1.5 },
                                                 { QStringLiteral("longitude"), 2 } } }))
                        .endsWith(QStringLiteral("-> 3.5")));
    EXPECT_TRUE(resultText(invoke("places")).contains(QStringLiteral("\"latitude\":64")))
            << resultText(invoke("places")).toStdString();
    // A QVariant parameter gets the value itself, of the type JSON gives it.
    EXPECT_TRUE(resultText(invoke("typed", { QStringLiteral("a") }))
                        .endsWith(QStringLiteral("-> \"QString:a\"")))
            << resultText(invoke("typed", { QStringLiteral("a") })).toStdString();
    EXPECT_TRUE(resultText(invoke("typed", { true })).endsWith(QStringLiteral("-> \"bool:true\"")))
            << resultText(invoke("typed", { true })).toStdString();
    // A misspelt argument is refused, rather than leaving the call with none.
    const QString misspelt =
            resultText(client->callTool(QStringLiteral("object_invoke"),
                                        { { QStringLiteral("object"), QStringLiteral("target") },
                                          { QStringLiteral("method"), QStringLiteral("add") },
                                          { QStringLiteral("arguments"), QJsonArray{ 2, 3 } } }));
    EXPECT_TRUE(misspelt.contains(QStringLiteral("unknown argument 'arguments'")))
            << misspelt.toStdString();
    invoke("setMode", { QStringLiteral("Broken") });
    EXPECT_EQ(target->m_mode, TestObject::Broken);

    QJsonObject r = invoke("add", { 1 });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Candidates: add(int a, int b)")))
            << resultText(r).toStdString();

    // By name, in any order (design 0164); every name, exactly.
    const auto byName = [&](const char *method, const QJsonObject &args) {
        return client->callTool(QStringLiteral("object_invoke"),
                                { { QStringLiteral("object"), QStringLiteral("target") },
                                  { QStringLiteral("method"), QString::fromLatin1(method) },
                                  { QStringLiteral("args"), args } });
    };
    EXPECT_TRUE(
            resultText(byName("add", { { QStringLiteral("b"), 3 }, { QStringLiteral("a"), 2 } }))
                    .endsWith(QStringLiteral("-> 5")));
    r = byName("add", { { QStringLiteral("a"), 2 } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral("No overload of 'add' takes these names (a). Candidates: add(int a, "
                           "int b)")))
            << resultText(r).toStdString();
    r = byName("add", { { QStringLiteral("a"), 2 }, { QStringLiteral("bb"), 3 } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    // A parameter declared without a name can't be given by name.
    r = byName("takeOpaque", { { QStringLiteral("x"), 1 } });
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("takes its arguments in order")))
            << resultText(r).toStdString();
    EXPECT_FALSE(
            resultText(byName("add", { { QStringLiteral("a"), 1 }, { QStringLiteral("b"), 1 } }))
                    .contains(QStringLiteral("in order")));
    r = client->callTool(QStringLiteral("object_invoke"),
                         { { QStringLiteral("object"), QStringLiteral("target") },
                           { QStringLiteral("method"), QStringLiteral("add") },
                           { QStringLiteral("args"), QStringLiteral("2, 3") } });
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("must be of type array or object")))
            << resultText(r).toStdString();
    r = invoke("add", { QJsonObject(), 1 });
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Cannot convert")));
    r = invoke("takeOpaque", { 1 });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    r = invoke("nothing");
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("has no method named")));
    QJsonArray many;
    for (int i = 0; i < 11; ++i)
        many.append(i);
    EXPECT_TRUE(resultText(invoke("add", many)).contains(QStringLiteral("At most 10")));
    EXPECT_TRUE(client->callTool(QStringLiteral("object_invoke"),
                                 { { QStringLiteral("object"), QStringLiteral("nobody") },
                                   { QStringLiteral("method"), QStringLiteral("x") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
}

// Design 0092: a property holding a large list is cut in object_inspect, as text and as
// structure, with a note saying how to read the rest; a dynamic property's line is cut too.
TEST_F(IntrospectionTest, InspectCutsLargeValues)
{
    QVariantList list;
    for (int i = 0; i < 10000; ++i)
        list << i;
    target->setProperty("big", list);
    target->setProperty("long", QString(5000, QLatin1Char('x')));
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("target") } });
    // Design 0094: each cut line says so, and the note says how to read it whole.
    EXPECT_TRUE(t.contains(QStringLiteral("big (dynamic) = [0,1,2,")));
    EXPECT_TRUE(t.contains(QStringLiteral("... (cut)")));
    EXPECT_TRUE(t.contains(QStringLiteral("Note: a value marked (cut) is longer than its line. "
                                          "Read it whole, a part at a time, with \"property\": "
                                          "its name, and \"from\".")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("qml_eval"))) << t.toStdString();
    for (const QString &line : t.split(QLatin1Char('\n'))) {
        EXPECT_LE(line.size(), 260) << line.toStdString();
    }

    const QJsonObject r = client->callToolWithMeta(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("target") } }, structuredMeta());
    const QJsonObject s = r.value(QStringLiteral("structuredContent")).toObject();
    const QJsonArray big =
            propertyNamed(s, QStringLiteral("big")).value(QStringLiteral("value")).toArray();
    ASSERT_EQ(big.size(), 201);
    EXPECT_EQ(big.last().toString(), QStringLiteral("\u2026 9800 more"));
    EXPECT_TRUE(propertyNamed(s, QStringLiteral("long"))
                        .value(QStringLiteral("value"))
                        .toString()
                        .endsWith(QStringLiteral("(5000 characters)")));
}

// Design 0094: "property" reads one value within the budget, a part at a time; each part
// says where the next starts, as text and as structure.
TEST_F(IntrospectionTest, AValueIsReadAPartAtATime)
{
    QVariantList list;
    for (int i = 0; i < 1000; ++i)
        list << i;
    target->setProperty("samples", list);
    const auto part = [this](const QJsonObject &more) {
        QJsonObject args{ { QStringLiteral("object"), QStringLiteral("target") },
                          { QStringLiteral("property"), QStringLiteral("samples") } };
        for (auto it = more.begin(); it != more.end(); ++it)
            args.insert(it.key(), it.value());
        return text(QStringLiteral("object_inspect"), args);
    };
    QString t = part({ });
    EXPECT_TRUE(
            t.startsWith(QStringLiteral("samples: QVariantList, elements 0-199 of 1000\n[0,1,")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral(",199]\n"))) << t.toStdString();
    EXPECT_TRUE(t.endsWith(QStringLiteral("Read on with \"from\": 200."))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("signals:"))); // the value alone

    t = part({ { QStringLiteral("from"), 200 } });
    EXPECT_TRUE(t.contains(QStringLiteral("elements 200-399 of 1000\n[200,201,")))
            << t.toStdString();
    t = part({ { QStringLiteral("from"), 950 } });
    EXPECT_TRUE(t.contains(QStringLiteral("elements 950-999 of 1000"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("Read on"))) << t.toStdString();

    const QJsonObject r =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("target") },
                                       { QStringLiteral("property"), QStringLiteral("samples") },
                                       { QStringLiteral("from"), 400 } },
                                     structuredMeta());
    const QJsonObject s = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(s.value(QStringLiteral("property")).toString(), QStringLiteral("samples"));
    EXPECT_EQ(s.value(QStringLiteral("unit")).toString(), QStringLiteral("elements"));
    EXPECT_EQ(s.value(QStringLiteral("size")).toInt(), 1000);
    EXPECT_EQ(s.value(QStringLiteral("from")).toInt(), 400);
    EXPECT_EQ(s.value(QStringLiteral("to")).toInt(), 600);
    const QJsonArray values = s.value(QStringLiteral("value")).toArray();
    ASSERT_EQ(values.size(), 200);
    EXPECT_EQ(values.first().toInt(), 400);

    // A short value is read whole, and says nothing more.
    t = text(QStringLiteral("object_inspect"),
             { { QStringLiteral("object"), QStringLiteral("target") },
               { QStringLiteral("property"), QStringLiteral("number") } });
    EXPECT_EQ(t, QStringLiteral("number: int\n0"));
}

// Design 0094: a path reads inside a value: a list's index, a map's key (with JSON
// Pointer's escapes) and a gadget's property; a long string there reads in parts.
TEST_F(IntrospectionTest, APathReadsInsideAValue)
{
    const QString longText = QString(2500, QLatin1Char('a')) + QString(500, QLatin1Char('b'));
    target->setProperty("notes",
                        QVariantList{ QStringLiteral("short"),
                                      QVariantMap{ { QStringLiteral("a/b~c"), longText } } });
    target->setProperty("area", QRect(1, 2, 30, 40));
    const auto read = [this](const QString &path, int from = 0) {
        return text(QStringLiteral("object_inspect"),
                    { { QStringLiteral("object"), QStringLiteral("target") },
                      { QStringLiteral("property"), path },
                      { QStringLiteral("from"), from } });
    };
    QString t = read(QStringLiteral("notes"));
    EXPECT_TRUE(t.startsWith(QStringLiteral("notes: QVariantList, 2 elements\n")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Cut inside this part: notes/1. Read each with "
                                          "\"property\": its path.")))
            << t.toStdString();
    t = read(QStringLiteral("notes/1"));
    EXPECT_TRUE(t.contains(QStringLiteral("Cut inside this part: notes/1/a~1b~0c.")))
            << t.toStdString();
    t = read(QStringLiteral("notes/1/a~1b~0c"), 2000);
    EXPECT_TRUE(t.startsWith(QStringLiteral("notes/1/a~1b~0c: QString, characters 2000-2999 of "
                                            "3000\n\"")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QString(500, QLatin1Char('a')) + QString(500, QLatin1Char('b'))));
    EXPECT_EQ(read(QStringLiteral("area/width")), QStringLiteral("area/width: number\n30"));
    EXPECT_EQ(read(QStringLiteral("/notes/0")),
              QStringLiteral("notes/0: QString, 5 characters\n\"short\""));
}

// Design 0094: a part never splits a character, in a string or a byte array's UTF-8.
TEST_F(IntrospectionTest, APartDoesntSplitACharacter)
{
    target->setProperty("emoji", QString(1999, QLatin1Char('x')) + QStringLiteral("\U0001F600yz"));
    QString t = text(QStringLiteral("object_inspect"),
                     { { QStringLiteral("object"), QStringLiteral("target") },
                       { QStringLiteral("property"), QStringLiteral("emoji") } });
    EXPECT_TRUE(t.contains(QStringLiteral("characters 0-1998 of 2003"))) << t.toStdString();
    EXPECT_TRUE(t.endsWith(QStringLiteral("Read on with \"from\": 1999."))) << t.toStdString();
    // Asked to start inside it, the part starts at the character.
    t = text(QStringLiteral("object_inspect"),
             { { QStringLiteral("object"), QStringLiteral("target") },
               { QStringLiteral("property"), QStringLiteral("emoji") },
               { QStringLiteral("from"), 2000 } });
    EXPECT_TRUE(t.contains(QStringLiteral("characters 1999-2002 of 2003\n\"\U0001F600yz\"")))
            << t.toStdString();

    target->setProperty("utf8", QByteArray(1999, 'x') + QByteArray("\xC3\xA9z"));
    t = text(QStringLiteral("object_inspect"),
             { { QStringLiteral("object"), QStringLiteral("target") },
               { QStringLiteral("property"), QStringLiteral("utf8") } });
    EXPECT_TRUE(t.contains(QStringLiteral("bytes 0-1998 of 2002"))) << t.toStdString();
    t = text(QStringLiteral("object_inspect"),
             { { QStringLiteral("object"), QStringLiteral("target") },
               { QStringLiteral("property"), QStringLiteral("utf8") },
               { QStringLiteral("from"), 2000 } });
    EXPECT_TRUE(t.contains(QStringLiteral("bytes 1999-2001 of 2002\n\"éz\""))) << t.toStdString();
}

// Design 0094: what can't be read is a tool error that says what there is.
TEST_F(IntrospectionTest, AWrongPathSaysWhatThereIs)
{
    target->setProperty("samples", QVariantList{ 1, 2, 3 });
    target->setProperty("config", QVariantMap{ { QStringLiteral("host"), QStringLiteral("h") } });
    const auto error = [this](const QString &path, const QJsonValue &from = QJsonValue()) {
        QJsonObject args{ { QStringLiteral("object"), QStringLiteral("target") },
                          { QStringLiteral("property"), path } };
        if (!from.isNull())
            args.insert(QStringLiteral("from"), from);
        const QJsonObject r = client->callTool(QStringLiteral("object_inspect"), args);
        EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << path.toStdString();
        return r.value(QStringLiteral("content"))
                .toArray()
                .at(0)
                .toObject()
                .value(QStringLiteral("text"))
                .toString();
    };
    // The names that come close, then why a getter can't be read (design 0100).
    EXPECT_TRUE(error(QStringLiteral("sample"))
                        .startsWith(QStringLiteral("SondeTest::TestObject has no property "
                                                   "\"sample\". Properties whose names contain "
                                                   "it: samples. Sonde reads what Qt's "
                                                   "meta-object knows")));
    EXPECT_EQ(error(QStringLiteral("samples/3")),
              QStringLiteral("At samples: \"3\" isn't an index of the QVariantList: it has 3 "
                             "elements."));
    EXPECT_EQ(
            error(QStringLiteral("config/port")),
            QStringLiteral("At config: The QVariantMap has no key \"port\"; its keys are: host."));
    EXPECT_EQ(error(QStringLiteral("config/host/0")),
              QStringLiteral("At config/host: The QString has no parts to read \"0\" in."));
    EXPECT_EQ(error(QStringLiteral("samples"), 3),
              QStringLiteral("samples: \"from\" is 3, past the end: the value has 3 elements."));
    EXPECT_EQ(error(QStringLiteral("samples"), -1),
              QStringLiteral("\"from\" must be a whole number, 0 or more."));
    // The schema says an integer, which the server checks before the tool runs.
    EXPECT_TRUE(error(QStringLiteral("samples"), 1.5)
                        .startsWith(QStringLiteral("Invalid arguments: argument 'from'")));
}

// Design 0094: object_set's echo of a cut value points to "property".
TEST_F(IntrospectionTest, ACutEchoSaysHowToReadOn)
{
    QJsonArray list;
    for (int i = 0; i < 500; ++i)
        list.append(i);
    const QString t = text(QStringLiteral("object_set"),
                           { { QStringLiteral("object"), QStringLiteral("target") },
                             { QStringLiteral("property"), QStringLiteral("many") },
                             { QStringLiteral("value"), list } });
    EXPECT_TRUE(t.contains(QStringLiteral("Read the rest a part at a time with object_inspect's "
                                          "\"property\" and \"from\".")))
            << t.toStdString();
}

TEST_F(IntrospectionTest, InspectReadsAListOfProperties)
{
    // Just these, one line each; a wrong name doesn't lose the rest (design 0100).
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("target") },
                             { QStringLiteral("properties"),
                               QJsonArray{ QStringLiteral("number"), QStringLiteral("text"),
                                           QStringLiteral("nosuch") } } });
    EXPECT_TRUE(t.contains(QStringLiteral("  number: int = 0\n  text: QString = \"hello\"\n"
                                          "  nosuch: (no such property)")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("inherits:"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("visible"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("A plain C++ getter isn't there"))) << t.toStdString();

    // As data: the same shape as object_inspect's, with just these, and what was missing.
    const QJsonObject s =
            client->callToolWithMeta(
                          QStringLiteral("object_inspect"),
                          { { QStringLiteral("object"), QStringLiteral("target") },
                            { QStringLiteral("properties"),
                              QJsonArray{ QStringLiteral("number"), QStringLiteral("nosuch") } } },
                          structuredMeta())
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    EXPECT_EQ(s.value(QStringLiteral("spec")).toString(), ObjectTree::idFor(target));
    EXPECT_EQ(s.value(QStringLiteral("class")).toString(), QStringLiteral("SondeTest::TestObject"));
    const QJsonArray properties = s.value(QStringLiteral("properties")).toArray();
    ASSERT_EQ(properties.size(), 1);
    EXPECT_EQ(properties.at(0).toObject().value(QStringLiteral("value")).toInt(-1), 0);
    EXPECT_EQ(s.value(QStringLiteral("missing")).toArray(), QJsonArray{ QStringLiteral("nosuch") });

    // Not with "property" or "filter", and not empty.
    EXPECT_TRUE(fails(QStringLiteral("object_inspect"),
                      { { QStringLiteral("object"), QStringLiteral("target") },
                        { QStringLiteral("properties"), QJsonArray{ QStringLiteral("number") } },
                        { QStringLiteral("filter"), QStringLiteral("n") } }));
    EXPECT_TRUE(fails(QStringLiteral("object_inspect"),
                      { { QStringLiteral("object"), QStringLiteral("target") },
                        { QStringLiteral("properties"), QJsonArray{ } } }));
}

TEST_F(IntrospectionTest, ANameThatIsntAPropertySaysWhatToDo)
{
    // An invokable is named, with the tool that calls it; anything else gets the reason a
    // C++ getter can't be read (design 0100).
    QJsonObject r = client->callTool(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("target") },
                                       { QStringLiteral("property"), QStringLiteral("origin") } });
    QString t = r.value(QStringLiteral("content"))
                        .toArray()
                        .at(0)
                        .toObject()
                        .value(QStringLiteral("text"))
                        .toString();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(t.contains(QStringLiteral("origin() is a method Qt can call: use object_invoke.")))
            << t.toStdString();
    r = client->callTool(QStringLiteral("object_inspect"),
                         { { QStringLiteral("object"), QStringLiteral("target") },
                           { QStringLiteral("property"), QStringLiteral("isVisibleTo") } });
    t = r.value(QStringLiteral("content"))
                .toArray()
                .at(0)
                .toObject()
                .value(QStringLiteral("text"))
                .toString();
    EXPECT_TRUE(t.contains(QStringLiteral("A plain C++ getter isn't there"))) << t.toStdString();
}

TEST_F(IntrospectionTest, AClassSearchSaysWhereEachMatchIs)
{
    // Two timers in different places look alike without it (design 0100).
    const auto *left = new QTimer(target);
    const auto *right = new QTimer(hidden);
    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("className"), QStringLiteral("QTimer") } });
    EXPECT_TRUE(t.contains(ObjectTree::describeBrief(left) + QStringLiteral(" in ")
                           + ObjectTree::describeBrief(target)))
            << t.toStdString();
    EXPECT_TRUE(t.contains(ObjectTree::describeBrief(right) + QStringLiteral(" in ")
                           + ObjectTree::describeBrief(hidden)))
            << t.toStdString();
}

TEST_F(IntrospectionTest, ASeveralMatchesNoteIsGivenOnceASession)
{
    // Given again only when the spec then means another object (design 0100).
    const auto notes = [this] {
        return client->callTool(QStringLiteral("object_inspect"),
                                { { QStringLiteral("object"),
                                    QStringLiteral("iroot/SondeTest::TestObject") },
                                  { QStringLiteral("properties"),
                                    QJsonArray{ QStringLiteral("text") } } })
                       .value(QStringLiteral("content"))
                       .toArray()
                       .size()
                - 1;
    };
    EXPECT_EQ(notes(), 1);
    EXPECT_EQ(notes(), 0);
    target->m_visible = false; // now the one under the hidden one is the first visible
    EXPECT_EQ(notes(), 1);
    EXPECT_EQ(notes(), 0);

    // Another session is told too.
    LocalClient other(name);
    other.initialize();
    EXPECT_EQ(other.callTool(QStringLiteral("object_inspect"),
                             { { QStringLiteral("object"),
                                 QStringLiteral("iroot/SondeTest::TestObject") } })
                      .value(QStringLiteral("content"))
                      .toArray()
                      .size(),
              2);
}

TEST_F(IntrospectionTest, HiddenSubtreesAreCountedWhenVisibleOnlyWasAsked)
{
    // The agent asked to leave them out: a count, not the list (design 0100).
    const QString asked = text(QStringLiteral("object_tree"),
                               { { QStringLiteral("root"), QStringLiteral("iroot") },
                                 { QStringLiteral("visibleOnly"), true } });
    EXPECT_TRUE(asked.contains(QStringLiteral("(1 hidden subtree(s) left out.)")))
            << asked.toStdString();
    EXPECT_FALSE(asked.contains(QStringLiteral("hiddenOne"))) << asked.toStdString();
    const QString byDefault = text(QStringLiteral("object_tree"),
                                   { { QStringLiteral("root"), QStringLiteral("iroot") } });
    EXPECT_TRUE(byDefault.contains(QStringLiteral("hidden subtree(s) omitted")))
            << byDefault.toStdString();
}

// Design 0194: object_inspect lists an object's event filters in the order they run (the
// last installed first), counts Sonde's own, and drops one that was deleted.
TEST_F(IntrospectionTest, InspectListsAnObjectsEventFiltersInTheOrderTheyRun)
{
    const QJsonObject args{ { QStringLiteral("object"), QStringLiteral("target") } };
    EXPECT_FALSE(
            text(QStringLiteral("object_inspect"), args).contains(QStringLiteral("event filters")));

    TestObject first(nullptr, QStringLiteral("firstFilter"));
    auto *second = new TestObject(nullptr, QStringLiteral("secondFilter"));
    QObject sondes;
    target->installEventFilter(&first);
    target->installEventFilter(second);
    Detail::installSondesEventFilter(target, &sondes);
    QString inspected = text(QStringLiteral("object_inspect"), args);
    EXPECT_TRUE(inspected.contains(
            QStringLiteral("\nevent filters (run first to last): %1, %2, and 1 "
                           "of Sonde's\n")
                    .arg(ObjectTree::describeBrief(second), ObjectTree::describeBrief(&first))))
            << inspected.toStdString();

    delete second;
    target->removeEventFilter(&first);
    inspected = text(QStringLiteral("object_inspect"), args);
    EXPECT_TRUE(inspected.contains(QStringLiteral("\nevent filters: only Sonde's own (1)\n")))
            << inspected.toStdString();
    target->removeEventFilter(&sondes);
}

// Design 0194, D4: where the layout's check failed, the line says so, and lists nothing.
TEST_F(IntrospectionTest, InspectSaysWhenEventFiltersCantBeRead)
{
    QObject filter;
    target->installEventFilter(&filter);
    Detail::forceEventFiltersProblemForTest(QStringLiteral("a test's problem"));
    const QString inspected = text(QStringLiteral("object_inspect"),
                                   { { QStringLiteral("object"), QStringLiteral("target") } });
    Detail::forceEventFiltersProblemForTest({ });
    target->removeEventFilter(&filter);
    EXPECT_TRUE(inspected.contains(
            QStringLiteral("\nevent filters: unknown: Sonde can't read them in Qt %1 (a test's "
                           "problem)\n")
                    .arg(QString::fromLatin1(qVersion()))))
            << inspected.toStdString();
    EXPECT_TRUE(Detail::eventFiltersProblem().isEmpty())
            << "this Qt's layout isn't as Sonde expects";
}

// Design 0194: app_info lists the application object's filters, and counts Sonde's own.
TEST(EventFilters, AppInfoListsTheApplicationsFilters)
{
    Server server;
    installStateTools(server);
    const QString name = uniqueName(QStringLiteral("app-filters"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();
    TestObject keys(nullptr, QStringLiteral("keyCatcher"));
    QObject sondes;
    QCoreApplication::instance()->installEventFilter(&keys);
    Detail::installSondesEventFilter(QCoreApplication::instance(), &sondes);
    const QJsonObject info = client.callTool(QStringLiteral("app_info"), { })
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject();
    QCoreApplication::instance()->removeEventFilter(&keys);
    QCoreApplication::instance()->removeEventFilter(&sondes);
    const QJsonArray filters = info.value(QStringLiteral("eventFilters")).toArray();
    ASSERT_EQ(filters.size(), 1) << QJsonDocument(info).toJson().toStdString();
    EXPECT_EQ(filters.at(0).toObject().value(QStringLiteral("object")).toString(),
              ObjectTree::idFor(&keys));
    EXPECT_EQ(filters.at(0).toObject().value(QStringLiteral("class")).toString(),
              QString::fromLatin1(keys.metaObject()->className()));
    EXPECT_GE(info.value(QStringLiteral("sondeEventFilters")).toInt(), 1);
}

namespace {

/// @brief The id of the value a cut return value's note says is kept (design 0195), or
///        empty.
QString keptId(const QString &reply)
{
    const QRegularExpressionMatch m =
            QRegularExpression(QStringLiteral("kept as (@0x[0-9a-f~]+) SondeValue#")).match(reply);
    return m.hasMatch() ? m.captured(1) : QString();
}

} // namespace

// Design 0195: a cut return value is kept, and object_inspect reads the rest a part at a
// time, without calling the method again.
TEST_F(IntrospectionTest, ACutReturnValueIsKeptAndReadOn)
{
    const QString reply =
            text(QStringLiteral("object_invoke"),
                 { { QStringLiteral("object"), QStringLiteral("target") },
                   { QStringLiteral("method"), QStringLiteral("describe") },
                   { QStringLiteral("args"), QJsonArray{ QString(2993, QLatin1Char('y')) } } });
    const QString id = keptId(reply);
    ASSERT_FALSE(id.isEmpty()) << reply.toStdString();
    EXPECT_TRUE(reply.contains(QStringLiteral("read on with object_inspect {\"object\": \"%1\", "
                                              "\"property\": \"value\", \"from\": 2000}.")
                                       .arg(id)))
            << reply.toStdString();
    EXPECT_FALSE(reply.contains(QStringLiteral("calling the method again")));

    const QString rest = text(QStringLiteral("object_inspect"),
                              { { QStringLiteral("object"), id },
                                { QStringLiteral("property"), QStringLiteral("value") },
                                { QStringLiteral("from"), 2000 } });
    EXPECT_TRUE(rest.startsWith(QStringLiteral("value: string, characters 2000-2999 of 3000\n\"")
                                + QString(1000, QLatin1Char('y')) + QLatin1Char('"')))
            << rest.toStdString();
    const QString inspected =
            text(QStringLiteral("object_inspect"), { { QStringLiteral("object"), id } });
    EXPECT_TRUE(inspected.startsWith(id + QStringLiteral(" SondeValue#describe")))
            << inspected.toStdString();
    // Found by its id only (D3).
    EXPECT_FALSE(text(QStringLiteral("object_tree"), { }).contains(QStringLiteral("SondeValue")));
}

// Design 0195: a cut list is read on from where it was cut, and into, by path; the method
// ran once.
TEST_F(IntrospectionTest, ACutListIsReadOnByPartAndPath)
{
    // Called in a session that then ends, and read on in another, as each sonde command is
    // a session of its own.
    QJsonObject r;
    {
        LocalClient caller(name);
        caller.initialize();
        r = caller.callToolWithMeta(QStringLiteral("object_invoke"),
                                    { { QStringLiteral("object"), QStringLiteral("target") },
                                      { QStringLiteral("method"), QStringLiteral("numbers") },
                                      { QStringLiteral("args"), QJsonArray{ 500 } } },
                                    { { QStringLiteral("sonde/structured"), true } });
    }
    QCoreApplication::processEvents(); // the session ends
    const QJsonObject data = r.value(QStringLiteral("structuredContent")).toObject();
    const QString id = data.value(QStringLiteral("kept")).toString();
    ASSERT_FALSE(id.isEmpty()) << QJsonDocument(r).toJson().toStdString();
    // 200 elements, then how many more: "… 300 more".
    EXPECT_EQ(data.value(QStringLiteral("value")).toArray().size(), 201);
    const QString reply = data.value(QStringLiteral("$message")).toString();
    EXPECT_TRUE(reply.contains(QStringLiteral("\"from\": 200}"))) << reply.toStdString();

    const QString last = text(QStringLiteral("object_inspect"),
                              { { QStringLiteral("object"), id },
                                { QStringLiteral("property"), QStringLiteral("value") },
                                { QStringLiteral("from"), 400 } });
    EXPECT_TRUE(last.startsWith(QStringLiteral("value: array, elements 400-499 of 500\n[400,")))
            << last.toStdString();
    const QString one = text(QStringLiteral("object_inspect"),
                             { { QStringLiteral("object"), id },
                               { QStringLiteral("property"), QStringLiteral("value/450") } });
    EXPECT_TRUE(one.contains(QStringLiteral("\n450"))) << one.toStdString();
    EXPECT_EQ(target->numbersCalls, 1);
}

// Design 0195: a cut list of objects is kept with each object's id, made while it was alive:
// read after the objects have gone, it gives the same ids, not a read of freed memory.
TEST_F(IntrospectionTest, AKeptListOfObjectsOutlivesThem)
{
    const QJsonObject data =
            client->callToolWithMeta(QStringLiteral("object_invoke"),
                                     { { QStringLiteral("object"), QStringLiteral("target") },
                                       { QStringLiteral("method"), QStringLiteral("makeChildren") },
                                       { QStringLiteral("args"), QJsonArray{ 250 } } },
                                     { { QStringLiteral("sonde/structured"), true } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    const QString id = data.value(QStringLiteral("kept")).toString();
    ASSERT_FALSE(id.isEmpty()) << QJsonDocument(data).toJson().toStdString();
    // The children it made: the last 250, after the fixture's own.
    const QObjectList all = target->children();
    ASSERT_GE(all.size(), 250);
    const QObjectList made = all.mid(all.size() - 250);
    QStringList ids;
    for (qsizetype i = 200; i < made.size(); ++i)
        ids << ObjectTree::idFor(made.at(i));
    qDeleteAll(made);

    const QJsonObject rest =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), id },
                                       { QStringLiteral("property"), QStringLiteral("value") },
                                       { QStringLiteral("from"), 200 } },
                                     { { QStringLiteral("sonde/structured"), true } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    QStringList read;
    for (const QJsonValue v : rest.value(QStringLiteral("value")).toArray())
        read << v.toString();
    EXPECT_EQ(read, ids) << QJsonDocument(rest).toJson().toStdString();
}

// Design 0195: a server keeps its last 32 cut values, whichever session asked; one more lets
// the first go, and its id says so. A value that fits isn't kept.
TEST_F(IntrospectionTest, AServerKeepsItsLastCutValues)
{
    const auto call = [this](int count) {
        return client
                ->callToolWithMeta(QStringLiteral("object_invoke"),
                                   { { QStringLiteral("object"), QStringLiteral("target") },
                                     { QStringLiteral("method"), QStringLiteral("numbers") },
                                     { QStringLiteral("args"), QJsonArray{ count } } },
                                   { { QStringLiteral("sonde/structured"), true } })
                .value(QStringLiteral("structuredContent"))
                .toObject();
    };
    EXPECT_FALSE(call(10).contains(QStringLiteral("kept")));
    const QString first = call(300).value(QStringLiteral("kept")).toString();
    ASSERT_FALSE(first.isEmpty());
    const QJsonObject inspectFirst{ { QStringLiteral("object"), first },
                                    { QStringLiteral("property"), QStringLiteral("value/250") } };
    EXPECT_FALSE(fails(QStringLiteral("object_inspect"), inspectFirst));
    QString last;
    for (int i = 0; i < Detail::kKeptValuesPerServer; ++i)
        last = call(300).value(QStringLiteral("kept")).toString();
    // The first goes on its thread's next turn.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const QJsonObject refused = client->callTool(QStringLiteral("object_inspect"), inspectFirst);
    EXPECT_TRUE(refused.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(QJsonDocument(refused).toJson().contains("is no longer kept"))
            << QJsonDocument(refused).toJson().toStdString();
    EXPECT_FALSE(fails(QStringLiteral("object_inspect"),
                       { { QStringLiteral("object"), last },
                         { QStringLiteral("property"), QStringLiteral("value/250") } }));
}

// A method returning QVariant gives the value inside, not the variant's debug text
// (rough edge, 2027-01-01).
TEST_F(IntrospectionTest, InvokeGivesTheValueInsideAReturnedVariant)
{
    const QString t = text(QStringLiteral("object_invoke"),
                           { { QStringLiteral("object"), QStringLiteral("target") },
                             { QStringLiteral("method"), QStringLiteral("echo") },
                             { QStringLiteral("args"), QJsonArray{ QStringLiteral("hello") } } });
    EXPECT_EQ(t, QStringLiteral("Invoked echo(QString) -> \"hello\"")) << t.toStdString();
}
