// Protocol dispatch, registries and Server API, exercised through the local
// socket transport.

#include <sonde/instance.h>
#include <sonde/schema.h>
#include <sonde/server.h>

#include "instance_p.h"
#include "server_p.h"
#include "testsupport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFileInfo>
#include <QtCore/QThread>
#include <QtNetwork/QTcpServer>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Fixture with a Server listening on a unique local socket.
class ServerTest : public ::testing::Test
{
protected:
    /// @brief Starts the local listener.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("sonde-test"));
        ASSERT_TRUE(server.listenLocal(name));
    }

    /// @brief Registers a tool with a typed schema used by several tests.
    void addSchemaTool()
    {
        ToolDefinition def;
        def.name = QStringLiteral("typed");
        def.inputSchema = QJsonObject{
            { QStringLiteral("type"), QStringLiteral("object") },
            { QStringLiteral("properties"),
              QJsonObject{
                      { QStringLiteral("s"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") } } },
                      { QStringLiteral("n"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("number") } } },
                      { QStringLiteral("i"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("integer") } } },
                      { QStringLiteral("b"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("boolean") } } },
                      { QStringLiteral("a"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("array") } } },
                      { QStringLiteral("o"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("object") } } },
                      { QStringLiteral("u"),
                        QJsonObject{ { QStringLiteral("type"),
                                       QJsonArray{ QStringLiteral("string"),
                                                   QStringLiteral("integer") } } } },
                      { QStringLiteral("e"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") },
                                     { QStringLiteral("enum"),
                                       QJsonArray{ QStringLiteral("x"), QStringLiteral("y") } } } },
                      { QStringLiteral("free"),
                        QJsonObject{
                                { QStringLiteral("description"), QStringLiteral("untyped") } } },
              } },
            { QStringLiteral("required"), QJsonArray{ QStringLiteral("s") } }
        };
        server.addTool(def,
                       [](const QJsonObject &) { return ToolResult::text(QStringLiteral("ok")); });
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
};

/// @brief The error object of a JSON-RPC response.
QJsonObject errorOf(const QJsonObject &response)
{
    return response.value(QStringLiteral("error")).toObject();
}

} // namespace

TEST_F(ServerTest, InitializeNegotiatesVersionAndReportsCapabilities)
{
    server.setServerInfo(QStringLiteral("srv"), QStringLiteral("1.2"));
    server.setInstructions(QStringLiteral("Be nice."));
    int started = 0;
    QJsonObject clientInfo;
    QObject::connect(&server, &Server::sessionStarted,
                     [&](const QString &, const QJsonObject &info) {
                         ++started;
                         clientInfo = info;
                     });
    LocalClient c(name);
    ASSERT_TRUE(c.isConnected());

    const QJsonObject r =
            c.initialize(QStringLiteral("2025-03-26")).value(QStringLiteral("result")).toObject();
    EXPECT_EQ(r.value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("2025-03-26"));
    EXPECT_EQ(r.value(QStringLiteral("serverInfo"))
                      .toObject()
                      .value(QStringLiteral("name"))
                      .toString(),
              QStringLiteral("srv"));
    EXPECT_EQ(r.value(QStringLiteral("serverInfo"))
                      .toObject()
                      .value(QStringLiteral("version"))
                      .toString(),
              QStringLiteral("1.2"));
    EXPECT_EQ(r.value(QStringLiteral("instructions")).toString(), QStringLiteral("Be nice."));
    const QJsonObject caps = r.value(QStringLiteral("capabilities")).toObject();
    EXPECT_TRUE(caps.contains(QStringLiteral("tools")));
    EXPECT_TRUE(caps.contains(QStringLiteral("resources")));
    EXPECT_TRUE(caps.contains(QStringLiteral("logging")));
    // In WorkerThread mode the reply comes from the worker, and the signal is posted to
    // this thread, so it may come a moment after the reply.
    ASSERT_TRUE(waitUntil([&] { return started == 1; }));
    EXPECT_EQ(clientInfo.value(QStringLiteral("name")).toString(), QStringLiteral("gtest"));

    // Re-initializing the same session does not start a new one. (A second signal would
    // be posted the same way, so give it the time a first one takes.)
    c.initialize(QStringLiteral("1999-01-01"));
    spin(100);
    EXPECT_EQ(started, 1);
}

TEST_F(ServerTest, UnknownProtocolVersionGetsLatest)
{
    LocalClient c(name);
    const QJsonObject r =
            c.initialize(QStringLiteral("1999-01-01")).value(QStringLiteral("result")).toObject();
    EXPECT_EQ(r.value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("2025-11-25"));
    EXPECT_FALSE(r.contains(QStringLiteral("instructions")));
}

TEST_F(ServerTest, DefaultServerInfoComesFromApplication)
{
    EXPECT_EQ(server.serverName(), QStringLiteral("sonde-core-tests"));
    EXPECT_EQ(server.serverVersion(), QStringLiteral("9.9"));
    server.setServerInfo(QStringLiteral("a"), QStringLiteral("b"));
    EXPECT_EQ(server.serverName(), QStringLiteral("a"));
    EXPECT_EQ(server.serverVersion(), QStringLiteral("b"));
}

TEST_F(ServerTest, InstructionsAppendDeduplicates)
{
    server.appendInstructions(QStringLiteral("one"));
    server.appendInstructions(QStringLiteral("two"));
    server.appendInstructions(QStringLiteral("one"));
    EXPECT_EQ(server.instructions(), QStringLiteral("one\n\ntwo"));
}

TEST_F(ServerTest, PingAndUnknownMethod)
{
    LocalClient c(name);
    c.initialize();
    EXPECT_TRUE(
            c.request(QStringLiteral("ping")).value(QStringLiteral("result")).toObject().isEmpty());
    EXPECT_EQ(errorOf(c.request(QStringLiteral("does/not/exist")))
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32601);
}

TEST_F(ServerTest, MalformedMessages)
{
    LocalClient c(name);
    c.sendRaw("{not json\n");
    // Parse errors come back with id null (filed under -1 by the client).
    EXPECT_EQ(errorOf(c.waitForResponse(-1)).value(QStringLiteral("code")).toInt(), -32700);

    c.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":77}\n"); // no method, no result
    const QJsonObject r = c.waitForResponse(77);
    EXPECT_EQ(errorOf(r).value(QStringLiteral("code")).toInt(), -32600);

    // Responses from the client and empty lines are ignored silently.
    c.sendRaw("\n{\"jsonrpc\":\"2.0\",\"id\":5,\"result\":{}}\n");
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(ServerTest, ToolsListAndCall)
{
    ToolDefinition def;
    def.name = QStringLiteral("echo");
    def.description = QStringLiteral("Echo");
    server.addTool(def, [](const QJsonObject &args) {
        return ToolResult::text(args.value(QStringLiteral("msg")).toString());
    });
    EXPECT_TRUE(server.hasTool(QStringLiteral("echo")));
    EXPECT_EQ(server.toolNames(), QStringList{ QStringLiteral("echo") });

    LocalClient c(name);
    c.initialize();
    const QJsonArray tools = c.request(QStringLiteral("tools/list"))
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    ASSERT_EQ(tools.size(), 1);
    EXPECT_EQ(tools.at(0).toObject().value(QStringLiteral("name")).toString(),
              QStringLiteral("echo"));

    EXPECT_EQ(c.callToolText(QStringLiteral("echo"),
                             { { QStringLiteral("msg"), QStringLiteral("hey") } }),
              QStringLiteral("hey"));

    // Missing arguments object is fine.
    const QJsonObject r = c.request(QStringLiteral("tools/call"),
                                    { { QStringLiteral("name"), QStringLiteral("echo") } });
    EXPECT_TRUE(r.contains(QStringLiteral("result")));
}

TEST_F(ServerTest, ToolCallErrors)
{
    addSchemaTool();
    LocalClient c(name);
    c.initialize();
    QJsonObject r = c.request(QStringLiteral("tools/call"),
                              { { QStringLiteral("name"), QStringLiteral("nope") } });
    EXPECT_EQ(errorOf(r).value(QStringLiteral("code")).toInt(), -32602);

    r = c.request(QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("typed") },
                    { QStringLiteral("arguments"), QJsonArray{ 1 } } });
    EXPECT_EQ(errorOf(r).value(QStringLiteral("code")).toInt(), -32602);
}

TEST_F(ServerTest, SchemaValidation)
{
    addSchemaTool();
    LocalClient c(name);
    c.initialize();
    auto call = [&](const QJsonObject &args) { return c.callTool(QStringLiteral("typed"), args); };
    const auto text = [&](const QJsonObject &args) { return resultText(call(args)); };

    EXPECT_TRUE(text({ }).contains(QStringLiteral("missing required argument 's'")));
    EXPECT_EQ(text({ { QStringLiteral("s"), QStringLiteral("v") } }), QStringLiteral("ok"));

    const QJsonObject s{ { QStringLiteral("s"), QStringLiteral("v") } };
    const auto with = [&](const QString &k, const QJsonValue &v) {
        QJsonObject o = s;
        o.insert(k, v);
        return o;
    };

    EXPECT_TRUE(call(with(QStringLiteral("s"), 3)).value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(text(with(QStringLiteral("n"), QStringLiteral("x")))
                        .contains(QStringLiteral("type number")));
    EXPECT_EQ(text(with(QStringLiteral("n"), 1.5)), QStringLiteral("ok"));
    EXPECT_TRUE(text(with(QStringLiteral("i"), 1.5)).contains(QStringLiteral("type integer")));
    EXPECT_EQ(text(with(QStringLiteral("i"), 2)), QStringLiteral("ok"));
    EXPECT_TRUE(text(with(QStringLiteral("b"), 1)).contains(QStringLiteral("type boolean")));
    EXPECT_EQ(text(with(QStringLiteral("b"), true)), QStringLiteral("ok"));
    EXPECT_TRUE(
            text(with(QStringLiteral("a"), QJsonObject())).contains(QStringLiteral("type array")));
    EXPECT_EQ(text(with(QStringLiteral("a"), QJsonArray())), QStringLiteral("ok"));
    EXPECT_TRUE(
            text(with(QStringLiteral("o"), QJsonArray())).contains(QStringLiteral("type object")));
    EXPECT_EQ(text(with(QStringLiteral("o"), QJsonObject())), QStringLiteral("ok"));
    EXPECT_EQ(text(with(QStringLiteral("u"), 3)), QStringLiteral("ok"));
    EXPECT_TRUE(
            text(with(QStringLiteral("u"), true)).contains(QStringLiteral("string or integer")));
    EXPECT_EQ(text(with(QStringLiteral("e"), QStringLiteral("y"))), QStringLiteral("ok"));
    EXPECT_TRUE(text(with(QStringLiteral("e"), QStringLiteral("z")))
                        .contains(QStringLiteral("one of: x, y")));
    EXPECT_EQ(text(with(QStringLiteral("free"), 12)), QStringLiteral("ok"));
    // An argument the schema doesn't list is refused, naming the ones it does.
    const QString unknown = text(with(QStringLiteral("unknown"), 12));
    EXPECT_TRUE(unknown.contains(QStringLiteral("unknown argument 'unknown'")))
            << unknown.toStdString();
    EXPECT_TRUE(unknown.contains(QStringLiteral("a, b, e, free, i, n, o, s, u")))
            << unknown.toStdString();
    EXPECT_EQ(text(with(QStringLiteral("n"), QJsonValue::Null)), QStringLiteral("ok"));
}

TEST_F(ServerTest, UnknownArgumentsAndAdditionalProperties)
{
    const auto add = [&](const QString &toolName, const QJsonObject &schema) {
        ToolDefinition def;
        def.name = toolName;
        def.inputSchema = schema;
        server.addTool(def,
                       [](const QJsonObject &) { return ToolResult::text(QStringLiteral("ok")); });
    };
    const QJsonObject one{
        { QStringLiteral("x"), QJsonObject{ { QStringLiteral("type"), QStringLiteral("number") } } }
    };
    add(QStringLiteral("none"),
        QJsonObject{ { QStringLiteral("type"), QStringLiteral("object") },
                     { QStringLiteral("properties"), QJsonObject{ } } });
    add(QStringLiteral("free"), QJsonObject{ });
    add(QStringLiteral("open"),
        QJsonObject{ { QStringLiteral("properties"), one },
                     { QStringLiteral("additionalProperties"), true } });
    add(QStringLiteral("typedExtra"),
        QJsonObject{ { QStringLiteral("properties"), one },
                     { QStringLiteral("additionalProperties"), QJsonObject{ } } });
    add(QStringLiteral("closed"),
        QJsonObject{ { QStringLiteral("properties"), one },
                     { QStringLiteral("additionalProperties"), false } });
    LocalClient c(name);
    c.initialize();
    const QJsonObject extra{ { QStringLiteral("y"), 1 } };
    const auto text = [&](const char *tool) {
        return resultText(c.callTool(QString::fromLatin1(tool), extra));
    };

    EXPECT_TRUE(text("none").contains(QStringLiteral("takes no arguments")));
    EXPECT_EQ(text("free"), QStringLiteral("ok"));
    EXPECT_EQ(text("open"), QStringLiteral("ok"));
    EXPECT_EQ(text("typedExtra"), QStringLiteral("ok"));
    EXPECT_TRUE(
            text("closed").contains(QStringLiteral("unknown argument 'y' (the arguments are: x)")));
}

TEST_F(ServerTest, RemoveToolAndListChangedNotification)
{
    LocalClient c(name);
    c.initialize();
    const qsizetype before = c.notifications().size();
    ToolDefinition def;
    def.name = QStringLiteral("t");
    server.addTool(def, [](const QJsonObject &) { return ToolResult(); });
    EXPECT_TRUE(c.waitForNotification(QStringLiteral("notifications/tools/list_changed"), 2000,
                                      before));

    EXPECT_TRUE(server.removeTool(QStringLiteral("t")));
    EXPECT_FALSE(server.removeTool(QStringLiteral("t")));
    EXPECT_FALSE(server.hasTool(QStringLiteral("t")));
}

TEST_F(ServerTest, Resources)
{
    ResourceDefinition text;
    text.uri = QStringLiteral("app://text");
    text.mimeType = QStringLiteral("text/plain");
    server.addResource(text, [](const QString &uri) {
        return ResourceContents::fromText(QStringLiteral("hello ") + uri, QString());
    });
    ResourceDefinition blob;
    blob.uri = QStringLiteral("app://blob");
    server.addResource(blob, [](const QString &) {
        return ResourceContents::fromBlob(QByteArray("\x00\x01", 2),
                                          QStringLiteral("application/x-test"));
    });

    LocalClient c(name);
    c.initialize();
    const QJsonArray list = c.request(QStringLiteral("resources/list"))
                                    .value(QStringLiteral("result"))
                                    .toObject()
                                    .value(QStringLiteral("resources"))
                                    .toArray();
    EXPECT_EQ(list.size(), 2);
    EXPECT_TRUE(c.request(QStringLiteral("resources/templates/list"))
                        .value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("resourceTemplates"))
                        .toArray()
                        .isEmpty());

    QJsonObject content = c.request(QStringLiteral("resources/read"),
                                    { { QStringLiteral("uri"), QStringLiteral("app://text") } })
                                  .value(QStringLiteral("result"))
                                  .toObject()
                                  .value(QStringLiteral("contents"))
                                  .toArray()
                                  .at(0)
                                  .toObject();
    EXPECT_EQ(content.value(QStringLiteral("text")).toString(), QStringLiteral("hello app://text"));
    EXPECT_EQ(content.value(QStringLiteral("mimeType")).toString(),
              QStringLiteral("text/plain")); // from definition

    content = c.request(QStringLiteral("resources/read"),
                        { { QStringLiteral("uri"), QStringLiteral("app://blob") } })
                      .value(QStringLiteral("result"))
                      .toObject()
                      .value(QStringLiteral("contents"))
                      .toArray()
                      .at(0)
                      .toObject();
    EXPECT_EQ(content.value(QStringLiteral("blob")).toString(), QStringLiteral("AAE="));
    EXPECT_EQ(content.value(QStringLiteral("mimeType")).toString(),
              QStringLiteral("application/x-test"));

    EXPECT_EQ(errorOf(c.request(QStringLiteral("resources/read"),
                                { { QStringLiteral("uri"), QStringLiteral("app://none") } }))
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32002);

    // Subscriptions.
    c.request(QStringLiteral("resources/subscribe"),
              { { QStringLiteral("uri"), QStringLiteral("app://text") } });
    qsizetype from = c.notifications().size();
    server.notifyResourceUpdated(QStringLiteral("app://text"));
    EXPECT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/resources/updated"), 2000, from));
    c.request(QStringLiteral("resources/unsubscribe"),
              { { QStringLiteral("uri"), QStringLiteral("app://text") } });
    from = c.notifications().size();
    server.notifyResourceUpdated(QStringLiteral("app://text"));
    EXPECT_FALSE(
            c.waitForNotification(QStringLiteral("notifications/resources/updated"), 200, from));

    EXPECT_TRUE(server.removeResource(QStringLiteral("app://blob")));
    EXPECT_FALSE(server.removeResource(QStringLiteral("app://blob")));
}

namespace {

/// @brief A template with @p uriTemplate and @p mimeType.
ResourceTemplateDefinition templateFor(const QString &uriTemplate,
                                       const QString &mimeType = QString())
{
    ResourceTemplateDefinition t;
    t.uriTemplate = uriTemplate;
    t.mimeType = mimeType;
    return t;
}

/// @brief A reader that answers with @p tag and the values, as "tag a=1 b=2".
ResourceTemplateReader tagged(const QString &tag)
{
    return [tag](const QString &, const QHash<QString, QString> &values) {
        QStringList keys = values.keys();
        keys.sort();
        QString text = tag;
        for (const QString &k : std::as_const(keys))
            text += u' ' + k + u'=' + values.value(k);
        return Expected<ResourceContents>(ResourceContents::fromText(text, QString()));
    };
}

/// @brief The first content entry of reading @p uri, or an empty object.
QJsonObject readContent(LocalClient &c, const QString &uri)
{
    return c.request(QStringLiteral("resources/read"), { { QStringLiteral("uri"), uri } })
            .value(QStringLiteral("result"))
            .toObject()
            .value(QStringLiteral("contents"))
            .toArray()
            .at(0)
            .toObject();
}

/// @brief The templates resources/templates/list gives.
QJsonArray templatesListed(LocalClient &c)
{
    return c.request(QStringLiteral("resources/templates/list"))
            .value(QStringLiteral("result"))
            .toObject()
            .value(QStringLiteral("resourceTemplates"))
            .toArray();
}

} // namespace

TEST_F(ServerTest, ResourceTemplatesAreListedAndRead)
{
    ResourceTemplateDefinition orders =
            templateFor(QStringLiteral("app://orders/{id}"), QStringLiteral("application/json"));
    orders.name = QStringLiteral("order");
    orders.description = QStringLiteral("One order; order_list names them");
    ASSERT_TRUE(server.addResourceTemplate(orders, tagged(QStringLiteral("order"))));
    ASSERT_TRUE(server.addResourceTemplate(templateFor(QStringLiteral("app://files/{+path}")),
                                           tagged(QStringLiteral("file"))));

    LocalClient c(name);
    c.initialize();
    const QJsonArray listed = templatesListed(c);
    ASSERT_EQ(listed.size(), 2);
    const QJsonObject first = listed.at(0).toObject();
    EXPECT_EQ(first.value(QStringLiteral("uriTemplate")).toString(),
              QStringLiteral("app://orders/{id}"));
    EXPECT_EQ(first.value(QStringLiteral("name")).toString(), QStringLiteral("order"));
    EXPECT_EQ(first.value(QStringLiteral("mimeType")).toString(),
              QStringLiteral("application/json"));
    EXPECT_EQ(listed.at(1).toObject().value(QStringLiteral("name")).toString(),
              QStringLiteral("app://files/{+path}")); // the template, with no name
    EXPECT_TRUE(c.request(QStringLiteral("resources/list"))
                        .value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("resources"))
                        .toArray()
                        .isEmpty()); // a template isn't a resource

    // The content names the URI read, and takes the template's MIME type.
    const QJsonObject content = readContent(c, QStringLiteral("app://orders/10%2042"));
    EXPECT_EQ(content.value(QStringLiteral("uri")).toString(),
              QStringLiteral("app://orders/10%2042"));
    EXPECT_EQ(content.value(QStringLiteral("text")).toString(), QStringLiteral("order id=10 42"));
    EXPECT_EQ(content.value(QStringLiteral("mimeType")).toString(),
              QStringLiteral("application/json"));
    // {name} stops at a slash, and an escaped one is part of the value; {+name} keeps them.
    EXPECT_TRUE(readContent(c, QStringLiteral("app://orders/10/items")).isEmpty());
    EXPECT_EQ(readContent(c, QStringLiteral("app://orders/a%2Fb"))
                      .value(QStringLiteral("text"))
                      .toString(),
              QStringLiteral("order id=a/b"));
    EXPECT_EQ(readContent(c, QStringLiteral("app://files/docs/intro.md"))
                      .value(QStringLiteral("text"))
                      .toString(),
              QStringLiteral("file path=docs/intro.md"));
    // A variable matches one character or more.
    EXPECT_TRUE(readContent(c, QStringLiteral("app://orders/")).isEmpty());
}

TEST_F(ServerTest, AReaderMayChangeTheTemplatesAndResources)
{
    // The 1.17.0 review: a reader that adds templates (the list grows, and may move), replaces
    // its own (destroying the function running) or replaces its resource ran on an entry
    // that was gone. Each is copied out before it runs; ASan sees it if not.
    const QString padding(1000, u'x'); // something for a destroyed copy to have freed
    ASSERT_TRUE(server.addResourceTemplate(
            templateFor(QStringLiteral("app://y/{a}"), QStringLiteral("text/plain")),
            [this, padding](const QString &, const QHash<QString, QString> &values) {
                for (int i = 0; i < 64; ++i) {
                    server.addResourceTemplate(
                            templateFor(QStringLiteral("app://more%1/{a}").arg(i)),
                            tagged(QStringLiteral("more")));
                }
                server.addResourceTemplate(templateFor(QStringLiteral("app://y/{a}")),
                                           tagged(QStringLiteral("replaced")));
                return Expected<ResourceContents>(ResourceContents::fromText(
                        values.value(QStringLiteral("a")) + padding.left(1), QString()));
            }));
    ResourceDefinition fixed;
    fixed.uri = QStringLiteral("app://y-fixed");
    fixed.mimeType = QStringLiteral("text/plain");
    server.addResource(fixed, [this, padding](const QString &) {
        ResourceDefinition again;
        again.uri = QStringLiteral("app://y-fixed");
        server.addResource(again, [](const QString &) {
            return ResourceContents::fromText(QStringLiteral("again"), QString());
        });
        return ResourceContents::fromText(QStringLiteral("first") + padding.left(1), QString());
    });

    LocalClient c(name);
    c.initialize();
    const QJsonObject read = readContent(c, QStringLiteral("app://y/1"));
    EXPECT_EQ(read.value(QStringLiteral("text")).toString(), QStringLiteral("1x"));
    EXPECT_EQ(read.value(QStringLiteral("mimeType")).toString(), QStringLiteral("text/plain"));
    EXPECT_EQ(readContent(c, QStringLiteral("app://y/1")).value(QStringLiteral("text")),
              QStringLiteral("replaced a=1"));
    const QJsonObject fixedRead = readContent(c, QStringLiteral("app://y-fixed"));
    EXPECT_EQ(fixedRead.value(QStringLiteral("text")).toString(), QStringLiteral("firstx"));
    EXPECT_EQ(fixedRead.value(QStringLiteral("mimeType")).toString(), QStringLiteral("text/plain"));
    EXPECT_EQ(readContent(c, QStringLiteral("app://y-fixed")).value(QStringLiteral("text")),
              QStringLiteral("again"));
}

TEST_F(ServerTest, AResourceAnswersBeforeATemplateAndTemplatesInTheOrderAdded)
{
    ASSERT_TRUE(server.addResourceTemplate(templateFor(QStringLiteral("app://x/{a}")),
                                           tagged(QStringLiteral("first"))));
    ASSERT_TRUE(server.addResourceTemplate(templateFor(QStringLiteral("app://x/{b}")),
                                           tagged(QStringLiteral("second"))));
    ResourceDefinition fixed;
    fixed.uri = QStringLiteral("app://x/fixed");
    server.addResource(fixed, [](const QString &) {
        return ResourceContents::fromText(QStringLiteral("fixed"), QString());
    });

    LocalClient c(name);
    c.initialize();
    EXPECT_EQ(readContent(c, QStringLiteral("app://x/fixed")).value(QStringLiteral("text")),
              QStringLiteral("fixed"));
    EXPECT_EQ(readContent(c, QStringLiteral("app://x/1")).value(QStringLiteral("text")),
              QStringLiteral("first a=1"));

    // Replacing the first keeps its place.
    ASSERT_TRUE(server.addResourceTemplate(templateFor(QStringLiteral("app://x/{a}")),
                                           tagged(QStringLiteral("replaced"))));
    EXPECT_EQ(readContent(c, QStringLiteral("app://x/1")).value(QStringLiteral("text")),
              QStringLiteral("replaced a=1"));
    const QJsonArray listed = templatesListed(c);
    ASSERT_EQ(listed.size(), 2);
    EXPECT_EQ(listed.at(0).toObject().value(QStringLiteral("uriTemplate")),
              QStringLiteral("app://x/{a}"));

    EXPECT_TRUE(server.removeResourceTemplate(QStringLiteral("app://x/{a}")));
    EXPECT_FALSE(server.removeResourceTemplate(QStringLiteral("app://x/{a}")));
    EXPECT_EQ(readContent(c, QStringLiteral("app://x/1")).value(QStringLiteral("text")),
              QStringLiteral("second b=1"));
    EXPECT_EQ(templatesListed(c).size(), 1);
}

TEST_F(ServerTest, ATemplatesReaderSaysWhyThereIsNoSuchResource)
{
    ASSERT_TRUE(server.addResourceTemplate(
            templateFor(QStringLiteral("app://orders/{id}")),
            [](const QString &,
               const QHash<QString, QString> &values) -> Expected<ResourceContents> {
                return failure(QStringLiteral("no order %1; the newest is 1041")
                                       .arg(values.value(QStringLiteral("id"))));
            }));
    // A later template that also matches isn't asked: the first one's answer is final.
    ASSERT_TRUE(server.addResourceTemplate(templateFor(QStringLiteral("app://orders/{n}")),
                                           tagged(QStringLiteral("later"))));

    LocalClient c(name);
    c.initialize();
    const QJsonObject error =
            errorOf(c.request(QStringLiteral("resources/read"),
                              { { QStringLiteral("uri"), QStringLiteral("app://orders/1042") } }));
    EXPECT_EQ(error.value(QStringLiteral("code")).toInt(), -32002);
    EXPECT_EQ(error.value(QStringLiteral("message")).toString(),
              QStringLiteral("Resource not found: no order 1042; the newest is 1041"));
    EXPECT_EQ(error.value(QStringLiteral("data")).toObject().value(QStringLiteral("uri")),
              QStringLiteral("app://orders/1042"));
}

TEST_F(ServerTest, TemplatesBeyondNameAndPlusNameAreRefused)
{
    const QStringList refused{
        QStringLiteral("app://fixed"), // no variable: a resource
        QStringLiteral("app://{a}{b}"), // nothing between them
        QStringLiteral("app://{+a}/{+b}"), // two that take slashes
        QStringLiteral("app://{a}/{a}"), // a name twice
        QStringLiteral("app://x{?q}"), // another operator
        QStringLiteral("app://{/path*}"),
        QStringLiteral("app://{a*}"), // explode
        QStringLiteral("app://{a:3}"), // prefix
        QStringLiteral("app://{a"), // unclosed
        QStringLiteral("app://a}"),        QStringLiteral("app://{}"),
    };
    for (const QString &t : refused) {
        EXPECT_FALSE(server.addResourceTemplate(templateFor(t), tagged(QStringLiteral("no"))))
                << t.toStdString();
    }
    LocalClient c(name);
    c.initialize();
    EXPECT_TRUE(templatesListed(c).isEmpty());
}

TEST_F(ServerTest, AddingATemplateSaysTheListChanged)
{
    LocalClient c(name);
    c.initialize();
    qsizetype from = c.notifications().size();
    ASSERT_TRUE(server.addResourceTemplate(templateFor(QStringLiteral("app://x/{a}")),
                                           tagged(QStringLiteral("x"))));
    EXPECT_TRUE(c.waitForNotification(QStringLiteral("notifications/resources/list_changed"), 2000,
                                      from));
    from = c.notifications().size();
    ASSERT_TRUE(server.removeResourceTemplate(QStringLiteral("app://x/{a}")));
    EXPECT_TRUE(c.waitForNotification(QStringLiteral("notifications/resources/list_changed"), 2000,
                                      from));
}

TEST_F(ServerTest, LoggingLevelFiltersLogMessages)
{
    LocalClient c(name);
    c.initialize();
    EXPECT_EQ(errorOf(c.request(QStringLiteral("logging/setLevel"),
                                { { QStringLiteral("level"), QStringLiteral("loud") } }))
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32602);
    c.request(QStringLiteral("logging/setLevel"),
              { { QStringLiteral("level"), QStringLiteral("error") } });

    const qsizetype from = c.notifications().size();
    server.sendLogMessage(LogLevel::Warning, QStringLiteral("x"), QStringLiteral("quiet"));
    EXPECT_FALSE(c.waitForNotification(QStringLiteral("notifications/message"), 200, from));
    server.sendLogMessage(LogLevel::Critical, QString(), QStringLiteral("loud"));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/message"), 2000, from));
    const QJsonObject params =
            c.notifications().constLast().value(QStringLiteral("params")).toObject();
    EXPECT_EQ(params.value(QStringLiteral("level")).toString(), QStringLiteral("critical"));
    EXPECT_FALSE(params.contains(QStringLiteral("logger")));
}

TEST_F(ServerTest, LegacyBatch)
{
    ToolDefinition def;
    def.name = QStringLiteral("echo");
    server.addTool(def, [](const QJsonObject &a) {
        return ToolResult::text(a.value(QStringLiteral("v")).toString());
    });
    LocalClient c(name);
    c.initialize();
    c.sendRaw(
            R"([{"jsonrpc":"2.0","id":100,"method":"ping"},)"
            R"({"jsonrpc":"2.0","method":"notifications/initialized"},)"
            R"({"jsonrpc":"2.0","id":101,"method":"tools/call","params":{"name":"echo","arguments":{"v":"b"}}}])"
            "\n");
    ASSERT_TRUE(waitUntil([&] { return !c.batches().isEmpty(); }));
    EXPECT_EQ(c.batches().constFirst().size(), 2);
}

TEST_F(ServerTest, BadBatchesAreAnswered)
{
    LocalClient c(name);
    c.initialize();
    c.sendRaw("[]\n");
    const QJsonObject empty = c.waitForResponse(-1); // id null
    EXPECT_EQ(empty.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
              -32600);
    c.sendRaw(R"([1,{"jsonrpc":"2.0","id":100,"method":"ping"}])"
              "\n");
    ASSERT_TRUE(waitUntil([&] { return !c.batches().isEmpty(); }));
    EXPECT_EQ(c.batches().constFirst().size(), 2); // the bad entry's error and the ping
}

TEST_F(ServerTest, SessionCountAndSignals)
{
    int ended = 0;
    QObject::connect(&server, &Server::sessionEnded, [&] { ++ended; });
    {
        LocalClient c(name);
        c.initialize();
        EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 1; }));
    }
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 0; }));
    // In WorkerThread mode the count drops on the worker, and the signal is
    // posted to this thread, so it may come a moment later.
    EXPECT_TRUE(waitUntil([&] { return ended == 1; }));

    // A connection that never initializes ends without a signal.
    {
        const LocalClient c(name);
        EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 1; }));
    }
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 0; }));
    spin(100); // time for a signal that shouldn't come
    EXPECT_EQ(ended, 1);
}

TEST_F(ServerTest, CloseEndsSessionsAndListeners)
{
    LocalClient c(name);
    c.initialize();
    ASSERT_TRUE(server.listenHttp());
    EXPECT_TRUE(server.isListeningHttp());
    EXPECT_TRUE(server.isListeningLocal());
    EXPECT_FALSE(server.localServerName().isEmpty());
    server.close();
    EXPECT_FALSE(server.isListeningHttp());
    EXPECT_FALSE(server.isListeningLocal());
    EXPECT_EQ(server.sessionCount(), 0);
    EXPECT_EQ(server.httpPort(), 0);
    EXPECT_TRUE(server.httpUrl().isEmpty());
    EXPECT_TRUE(server.localServerName().isEmpty());
}

TEST_F(ServerTest, DestructorWithLiveSessions)
{
    auto s = std::make_unique<Server>();
    const QString n = uniqueName(QStringLiteral("dtor"));
    ASSERT_TRUE(s->listenLocal(n));
    LocalClient c(n);
    c.initialize();
    EXPECT_TRUE(waitUntil([&] { return s->sessionCount() == 1; }));
    s.reset();
    EXPECT_TRUE(waitUntil([&] { return !c.isConnected(); }));
}

TEST(ServerHttp, UrlAndListenFailure)
{
    Server a;
    ASSERT_TRUE(a.listenHttp(QHostAddress::LocalHost, 0, QStringLiteral("rpc")));
    const QUrl url = a.httpUrl();
    EXPECT_EQ(url.host(), QStringLiteral("127.0.0.1"));
    EXPECT_EQ(url.path(), QStringLiteral("/rpc"));
    EXPECT_EQ(url.port(), a.httpPort());

    Server b;
    EXPECT_FALSE(b.listenHttp(QHostAddress::LocalHost, a.httpPort()));
    EXPECT_FALSE(b.isListeningHttp());

    Server any;
    ASSERT_TRUE(any.listenHttp(QHostAddress::AnyIPv4));
    EXPECT_EQ(any.httpUrl().host(), QStringLiteral("127.0.0.1"));

    Server v6;
    if (v6.listenHttp(QHostAddress::AnyIPv6)) {
        EXPECT_EQ(v6.httpUrl().host(), QStringLiteral("::1"));
    }
    Server v6local;
    if (v6local.listenHttp(QHostAddress::LocalHostIPv6)) {
        EXPECT_EQ(v6local.httpUrl().host(), QStringLiteral("::1"));
    }
}

namespace {

/// @brief Sets an environment variable for the lifetime of the object.
class EnvGuard
{
public:
    /// @brief Sets @p name to @p value (or unsets it when value is null).
    EnvGuard(const char *name, const QByteArray &value) : m_name(name)
    {
        if (value.isNull()) {
            qunsetenv(name);
        } else {
            qputenv(name, value);
        }
    }
    /// @brief Unsets the variable.
    ~EnvGuard() { qunsetenv(m_name); }
    EnvGuard(const EnvGuard &) = delete;
    EnvGuard &operator=(const EnvGuard &) = delete;

private:
    const char *m_name; ///< Variable name.
};

/// @brief A port that was free a moment ago.
quint16 freePort()
{
    QTcpServer probe;
    probe.listen(QHostAddress::LocalHost, 0);
    return probe.serverPort();
}

} // namespace

TEST(ServerEnvironment, NothingConfigured)
{
    const EnvGuard h("SONDE_HTTP", QByteArray());
    const EnvGuard l("SONDE_LOCAL", QByteArray());
    Server s;
    EXPECT_FALSE(s.listenFromEnvironment());
}

TEST(ServerEnvironment, PortOnlyWithToken)
{
    const quint16 port = freePort();
    const EnvGuard h("SONDE_HTTP", QByteArray::number(port));
    const EnvGuard t("SONDE_TOKEN", "sekrit");
    Server s;
    ASSERT_TRUE(s.listenFromEnvironment());
    EXPECT_EQ(s.httpPort(), port);
    EXPECT_EQ(http(port, "POST", "/mcp", { }, "{}").status, 401);
    EXPECT_EQ(http(port, "POST", "/mcp", { { "Authorization", "Bearer sekrit" } }, "{}").status,
              400);
}

TEST(ServerEnvironment, HostVariants)
{
    for (const QByteArray &host :
         { QByteArray("127.0.0.1"), QByteArray("localhost"), QByteArray("[::1]") }) {
        const quint16 port = freePort();
        const EnvGuard h("SONDE_HTTP", host + ':' + QByteArray::number(port));
        Server s;
        if (host == "[::1]") {
            s.listenFromEnvironment(); // IPv6 may be unavailable; only exercise the parsing
            continue;
        }
        EXPECT_TRUE(s.listenFromEnvironment()) << host.constData();
    }
}

TEST(ServerEnvironment, InvalidValues)
{
    // Only SONDE_HTTP: a SONDE_LOCAL from the shell (the Docker images set one) would listen,
    // and make an invalid SONDE_HTTP look like success.
    const EnvGuard l("SONDE_LOCAL", QByteArray());
    {
        const EnvGuard h("SONDE_HTTP", "not-a-port");
        Server s;
        EXPECT_FALSE(s.listenFromEnvironment());
    }
    {
        const EnvGuard h("SONDE_HTTP", "99999");
        Server s;
        EXPECT_FALSE(s.listenFromEnvironment());
    }
    {
        // An unparsable host is reported and falls back to localhost.
        const EnvGuard h("SONDE_HTTP", "bad host!:" + QByteArray::number(freePort()));
        Server s;
        EXPECT_TRUE(s.listenFromEnvironment());
    }
}

TEST(ServerEnvironment, NoInstanceKeyIsLongerThanTheLongest)
{
    // Design 0191: 3 words of at most 8 letters and 2 hyphens, as the smoke test's
    // LONGEST_INSTANCE_KEY assumes.
    const QString longest = Instance::longestKey();
    EXPECT_EQ(longest.size(), 26) << longest.toStdString();
    EXPECT_EQ(instanceKeyFor(QString()).count(u'-'), 2);
    for (int i = 0; i < 500; ++i) {
        const QString key = instanceKeyFor(QStringLiteral("/work/%1/app").arg(i));
        ASSERT_LE(key.size(), longest.size()) << key.toStdString();
    }
}

TEST(ServerEnvironment, InstanceKeysAreThreeWordsFromThePath)
{
    // Fixed vectors: the keys are part of each checkout's endpoints, so they must not change.
    EXPECT_EQ(instanceKeyFor(QStringLiteral("/work/viewer-a/build/viewer")),
              QStringLiteral("onion-candy-reason"));
    EXPECT_EQ(instanceKeyFor(QStringLiteral("/work/viewer-b/build/viewer")),
              QStringLiteral("cash-mom-hen"));
    EXPECT_EQ(instanceKeyFor(QString()), QStringLiteral("surface-snack-wine"));
    EXPECT_EQ(instanceKeyFor(QStringLiteral("/\u00fcn\u00efcode/app")),
              QStringLiteral("letter-smoke-bronze")); // UTF-8
    EXPECT_EQ(Instance::keyBits(QStringLiteral("/work/viewer-a/build/viewer")), 5193094552U);
    EXPECT_EQ(
            instanceKey(),
            instanceKeyFor(QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath()));
}

TEST(ServerEnvironment, InstancePlaceholders)
{
    const QString key = instanceKey();
    const quint64 bits = Instance::keyBits(
            QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath());
    EXPECT_EQ(Instance::expandLocal(QStringLiteral("app-{instance}")),
              QStringLiteral("app-") + key);
    EXPECT_EQ(Instance::expandLocal(QStringLiteral("fixed")), QStringLiteral("fixed"));

    QString error;
    EXPECT_EQ(Instance::expandHttp(QStringLiteral("8123"), &error), QStringLiteral("8123"));
    EXPECT_EQ(Instance::expandHttp(QStringLiteral("{instance}"), &error),
              QString::number(Instance::kDefaultPortLow + bits % 1000));
    EXPECT_EQ(Instance::expandHttp(QStringLiteral("0.0.0.0:{instance:20000-20009}"), &error),
              QStringLiteral("0.0.0.0:") + QString::number(20000 + bits % 10));
    EXPECT_EQ(Instance::expandHttp(QStringLiteral("{instance:30000-30000}"), &error),
              QStringLiteral("30000"));
    for (const QString &bad :
         { QStringLiteral("{instance:0-10}"), QStringLiteral("{instance:9000-8000}"),
           QStringLiteral("{instance:60000-70000}") }) {
        EXPECT_FALSE(Instance::expandHttp(bad, &error)) << bad.toStdString();
        EXPECT_TRUE(error.contains(QStringLiteral("invalid port range"))) << error.toStdString();
    }
}

TEST(ServerEnvironment, InstancePlaceholdersForAnotherExecutable)
{
    // What the sonde command computes for the application it starts.
    const QString path = QStringLiteral("/work/viewer-a/build/viewer");
    const quint64 bits = Instance::keyBits(path); // 5193094552
    QString error;
    const auto range = Instance::portRange(QStringLiteral("{instance:21000-21999}"), path, &error);
    ASSERT_TRUE(range.has_value()) << error.toStdString();
    EXPECT_EQ(range->low, 21000);
    EXPECT_EQ(range->high, 21999);
    EXPECT_EQ(range->first, 21000 + bits % 1000);
    EXPECT_EQ(Instance::expandHttp(QStringLiteral("{instance}"), path, &error),
              QString::number(Instance::kDefaultPortLow + bits % 1000));
    EXPECT_FALSE(Instance::portRange(QStringLiteral("8123"), path, &error).has_value());
    EXPECT_TRUE(error.isEmpty());
}

TEST(ServerEnvironment, InstanceInTheEnvironment)
{
    const QString n = uniqueName(QStringLiteral("env-{instance}"));
    const EnvGuard l("SONDE_LOCAL", n.toUtf8());
    const EnvGuard h("SONDE_HTTP", "{instance:9000-8000}"); // invalid: reported, HTTP not started
    Server s;
    ASSERT_TRUE(s.listenFromEnvironment());
    EXPECT_FALSE(s.isListeningHttp());
    EXPECT_TRUE(s.localServerName().contains(n.section(QStringLiteral("{instance}"), 0, 0)
                                             + instanceKey()))
            << s.localServerName().toStdString();
}

TEST(ServerEnvironment, InstancePortsSkipTakenOnes)
{
    // Design 0019: with {instance}, a taken port means the next one, not a failure.
    // ctest runs this test and its SONDE_THREADED copy at the same time, with the same
    // instance key: give each its own range, or they take each other's ports. Both are
    // below every system's ephemeral ports (Linux 32768-60999, macOS and Windows from
    // 49152), where any outgoing connection could take the port this expects to be next.
    const QByteArray spec = qEnvironmentVariableIsSet("SONDE_THREADED") ? "{instance:29110-29119}"
                                                                        : "{instance:29100-29109}";
    QString error;
    const auto range = Instance::portRange(QString::fromLatin1(spec), &error);
    ASSERT_TRUE(range) << error.toStdString();
    QTcpServer holder;
    ASSERT_TRUE(holder.listen(QHostAddress::LocalHost, range->first));
    const quint16 next = range->first == range->high ? range->low : range->first + 1;
    EXPECT_EQ(Instance::freePort(QHostAddress::LocalHost, *range), next);
    {
        const EnvGuard h("SONDE_HTTP", spec);
        const EnvGuard l("SONDE_LOCAL", QByteArray());
        Server s;
        ASSERT_TRUE(s.listenFromEnvironment());
        EXPECT_EQ(s.httpPort(), next);
    }
    // A range with no free port: one warning, no listener.
    const QByteArray only = "{instance:" + QByteArray::number(range->first) + '-'
            + QByteArray::number(range->first) + '}';
    const EnvGuard h("SONDE_HTTP", only);
    const EnvGuard l("SONDE_LOCAL", QByteArray());
    Server s;
    EXPECT_FALSE(s.listenFromEnvironment());
    // A fixed port that is taken still fails, as before.
    const EnvGuard fixed("SONDE_HTTP", QByteArray::number(range->first));
    Server t;
    EXPECT_FALSE(t.listenFromEnvironment());
}

TEST(ServerEnvironment, LocalSocket)
{
    const QString n = uniqueName(QStringLiteral("env"));
    const EnvGuard h("SONDE_HTTP", QByteArray());
    const EnvGuard l("SONDE_LOCAL", n.toUtf8());
    Server s;
    ASSERT_TRUE(s.listenFromEnvironment());
    EXPECT_TRUE(s.isListeningLocal());
    EXPECT_FALSE(s.isListeningHttp());
}

TEST(ServerAuth, TokenSetBeforeAndAfterListen)
{
    Server s;
    s.setHttpAuthToken(QStringLiteral("t1"));
    ASSERT_TRUE(s.listenHttp());
    EXPECT_EQ(http(s.httpPort(), "POST", "/mcp", { { "Authorization", "Bearer t1" } }, "{}").status,
              400);
    s.setHttpAuthToken(QStringLiteral("t2"));
    EXPECT_EQ(http(s.httpPort(), "POST", "/mcp", { { "Authorization", "Bearer t1" } }, "{}").status,
              401);
    EXPECT_EQ(http(s.httpPort(), "POST", "/mcp", { { "Authorization", "Bearer t2" } }, "{}").status,
              400);
}

// --- regressions from the code review -----------------------------------------

TEST_F(ServerTest, HugeIntegerArgumentIsValidatedWithoutOverflow)
{
    addSchemaTool();
    LocalClient c(name);
    c.initialize();
    const QJsonObject base{ { QStringLiteral("s"), QStringLiteral("v") } };
    QJsonObject args = base;
    args.insert(QStringLiteral("i"), 1e20); // a whole number far outside qint64
    EXPECT_EQ(resultText(c.callTool(QStringLiteral("typed"), args)), QStringLiteral("ok"));
    args.insert(QStringLiteral("i"), 1e20 + 0.5); // still whole at this magnitude
    EXPECT_EQ(resultText(c.callTool(QStringLiteral("typed"), args)), QStringLiteral("ok"));
    args.insert(QStringLiteral("i"), 2.5);
    EXPECT_TRUE(resultText(c.callTool(QStringLiteral("typed"), args))
                        .contains(QStringLiteral("type integer")));
}

TEST_F(ServerTest, DestructorEmitsNoSignalsForLocalSessions)
{
    auto s = std::make_unique<Server>();
    const QString n = uniqueName(QStringLiteral("quiet"));
    ASSERT_TRUE(s->listenLocal(n));
    int ended = 0;
    QObject::connect(s.get(), &Server::sessionEnded, [&] { ++ended; });
    LocalClient c(n);
    c.initialize();
    ASSERT_TRUE(waitUntil([&] { return s->sessionCount() == 1; }));
    s.reset();
    EXPECT_EQ(ended, 0);
}

TEST(ServerRestart, FailedHttpRelistenKeepsTheCurrentListener)
{
    QTcpServer blocker;
    ASSERT_TRUE(blocker.listen(QHostAddress::LocalHost, 0));
    Server s;
    ASSERT_TRUE(s.listenHttp());
    const quint16 port = s.httpPort();
    HttpClient c(port);
    c.initialize();

    EXPECT_FALSE(s.listenHttp(QHostAddress::LocalHost, blocker.serverPort()));
    EXPECT_TRUE(s.isListeningHttp());
    EXPECT_EQ(s.httpPort(), port);
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));

    // Restarting on the same port still works (it is released first).
    EXPECT_TRUE(s.listenHttp(QHostAddress::LocalHost, port));
    EXPECT_EQ(s.httpPort(), port);
}

TEST(ServerRestart, FailedLocalRelistenKeepsTheCurrentListener)
{
    const QString mine = uniqueName(QStringLiteral("mine"));
    const QString taken = uniqueName(QStringLiteral("taken"));
    Server other;
    ASSERT_TRUE(other.listenLocal(taken));
    Server s;
    ASSERT_TRUE(s.listenLocal(mine));
    LocalClient c(mine);
    c.initialize();

    EXPECT_FALSE(s.listenLocal(taken));
    EXPECT_TRUE(s.isListeningLocal());
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
    EXPECT_TRUE(LocalClient(mine).isConnected());

    // Same-name restart: allowed, and replaces the listener.
    EXPECT_TRUE(s.listenLocal(mine));
    EXPECT_TRUE(LocalClient(mine).isConnected());
}

TEST(Server, APostToTheEndedWorkerIsDropped)
{
    // ~Server runs what was posted to it after the worker has ended: a post
    // to the worker from there must not reach its deleted context.
    std::shared_ptr<HomeLink> worker;
    bool ran = false;
    {
        Server s(ServerThreading::WorkerThread);
        ASSERT_TRUE(s.listenLocal(uniqueName(QStringLiteral("ended"))));
        worker = ServerPrivate::get(&s)->ioLink;
        ASSERT_NE(worker->thread(), QThread::currentThread());
        QMetaObject::invokeMethod(
                &s, [&] { worker->post([&] { ran = true; }); }, Qt::QueuedConnection);
    }
    QCoreApplication::processEvents();
    EXPECT_FALSE(ran);
}
