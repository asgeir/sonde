// The server MCP's conformance suite runs against (design 0089): the suite's fixtures,
// the same names as its reference server, registered through Sonde's public API only.
// What the API can't register is in the expected-failures files, marked "API gap".
//
//     sonde-conformance-fixture [port]
//
// Listens on HTTP on localhost (port 0 picks one), and prints the endpoint URL on a line
// of its own once it is listening.

#include <sonde/server.h>
#include <sonde/types.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDataStream>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>

using namespace Sonde;

namespace {

/// @brief A 1x1 transparent PNG.
QByteArray tinyPng()
{
    return QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhf"
                                  "DwAChwGA60e6kgAAAABJRU5ErkJggg==");
}

/// @brief A WAV file of a few silent samples: 8 kHz, 8 bits, mono.
QByteArray tinyWav()
{
    const QByteArray samples(8, static_cast<char>(0x80));
    QByteArray wav;
    QDataStream out(&wav, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF", 4);
    out << static_cast<quint32>(36 + samples.size());
    out.writeRawData("WAVEfmt ", 8);
    // The fmt chunk: PCM, mono, 8000 samples and bytes a second, 1-byte frames, 8 bits.
    const quint32 fmtSize = 16;
    const quint16 pcm = 1;
    const quint16 channels = 1;
    const quint32 rate = 8000;
    const quint16 frameBytes = 1;
    const quint16 bits = 8;
    out << fmtSize << pcm << channels << rate << rate << frameBytes << bits;
    out.writeRawData("data", 4);
    out << static_cast<quint32>(samples.size());
    out.writeRawData(samples.constData(), static_cast<int>(samples.size()));
    return wav;
}

/// @brief A tool definition with only a name and a description.
ToolDefinition tool(const QString &name, const QString &description)
{
    ToolDefinition d;
    d.name = name;
    d.description = description;
    return d;
}

/// @brief The embedded resource block the suite expects in a tool's result.
QJsonObject embeddedResource()
{
    return { { QStringLiteral("type"), QStringLiteral("resource") },
             { QStringLiteral("resource"),
               QJsonObject{ { QStringLiteral("uri"), QStringLiteral("test://embedded-resource") },
                            { QStringLiteral("mimeType"), QStringLiteral("text/plain") },
                            { QStringLiteral("text"),
                              QStringLiteral("This is an embedded resource content.") } } } };
}

/// @brief A tool whose input schema uses JSON Schema 2020-12 keywords, which must reach
///        the client unchanged (SEP-1613).
ToolDefinition schema2020Tool()
{
    ToolDefinition d = tool(QStringLiteral("json_schema_2020_12_tool"),
                            QStringLiteral("Has a JSON Schema 2020-12 input schema."));
    const auto obj = [](std::initializer_list<QPair<QString, QJsonValue>> l) {
        return QJsonObject(l);
    };
    const auto str = obj({ { QStringLiteral("type"), QStringLiteral("string") } });
    const auto required = [&obj](const QString &name) {
        return obj({ { QStringLiteral("required"), QJsonArray{ name } } });
    };
    d.inputSchema = obj({
            { QStringLiteral("$schema"),
              QStringLiteral("https://json-schema.org/draft/2020-12/schema") },
            { QStringLiteral("type"), QStringLiteral("object") },
            { QStringLiteral("$defs"),
              obj({ { QStringLiteral("address"),
                      obj({ { QStringLiteral("$anchor"), QStringLiteral("addressDef") },
                            { QStringLiteral("type"), QStringLiteral("object") },
                            { QStringLiteral("properties"),
                              obj({ { QStringLiteral("street"), str },
                                    { QStringLiteral("city"), str } }) } }) } }) },
            { QStringLiteral("properties"),
              obj({ { QStringLiteral("name"), str },
                    { QStringLiteral("address"),
                      obj({ { QStringLiteral("$ref"), QStringLiteral("#/$defs/address") } }) },
                    { QStringLiteral("contactMethod"),
                      obj({ { QStringLiteral("type"), QStringLiteral("string") },
                            { QStringLiteral("enum"),
                              QJsonArray{ QStringLiteral("phone"), QStringLiteral("email") } } }) },
                    { QStringLiteral("phone"), str },
                    { QStringLiteral("email"), str } }) },
            { QStringLiteral("allOf"),
              QJsonArray{ obj({ { QStringLiteral("anyOf"),
                                  QJsonArray{ required(QStringLiteral("phone")),
                                              required(QStringLiteral("email")) } } }) } },
            { QStringLiteral("if"),
              obj({ { QStringLiteral("properties"),
                      obj({ { QStringLiteral("contactMethod"),
                              obj({ { QStringLiteral("const"), QStringLiteral("phone") } }) } }) },
                    { QStringLiteral("required"),
                      QJsonArray{ QStringLiteral("contactMethod") } } }) },
            { QStringLiteral("then"), required(QStringLiteral("phone")) },
            { QStringLiteral("else"), required(QStringLiteral("email")) },
            { QStringLiteral("additionalProperties"), false },
    });
    return d;
}

/// @brief Registers the suite's fixture tools.
void addTools(Server &server)
{
    server.addTool(tool(QStringLiteral("test_simple_text"), QStringLiteral("Returns text.")),
                   [](const QJsonObject &) {
                       return ToolResult::text(
                               QStringLiteral("This is a simple text response for testing."));
                   });
    server.addTool(tool(QStringLiteral("test_image_content"), QStringLiteral("Returns an image.")),
                   [](const QJsonObject &) {
                       return ToolResult::image(tinyPng(), QStringLiteral("image/png"));
                   });
    server.addTool(
            tool(QStringLiteral("test_audio_content"), QStringLiteral("Returns audio.")),
            [](const QJsonObject &) {
                ToolResult r;
                r.addContent(
                        { { QStringLiteral("type"), QStringLiteral("audio") },
                          { QStringLiteral("data"), QString::fromLatin1(tinyWav().toBase64()) },
                          { QStringLiteral("mimeType"), QStringLiteral("audio/wav") } });
                return r;
            });
    server.addTool(tool(QStringLiteral("test_embedded_resource"),
                        QStringLiteral("Returns an embedded resource.")),
                   [](const QJsonObject &) {
                       ToolResult r;
                       r.addContent(embeddedResource());
                       return r;
                   });
    server.addTool(tool(QStringLiteral("test_multiple_content_types"),
                        QStringLiteral("Returns text, an image and a resource.")),
                   [](const QJsonObject &) {
                       ToolResult r =
                               ToolResult::text(QStringLiteral("Multiple content types test:"));
                       r.addImage(tinyPng(), QStringLiteral("image/png"));
                       r.addContent(embeddedResource());
                       return r;
                   });
    server.addTool(tool(QStringLiteral("test_tool_with_logging"),
                        QStringLiteral("Sends three log messages, then returns.")),
                   [&server](const QJsonObject &) {
                       for (const char *step : { "Tool execution started", "Tool processing data",
                                                 "Tool execution completed" }) {
                           server.sendLogMessage(LogLevel::Info, QStringLiteral("conformance"),
                                                 QString::fromLatin1(step));
                       }
                       return ToolResult::text(QStringLiteral("Tool with logging executed."));
                   });
    // 2026-07-28's server-stateless calls it without a log level: nothing may be logged.
    server.addTool(tool(QStringLiteral("test_logging_tool"), QStringLiteral("Logs a message.")),
                   [&server](const QJsonObject &) {
                       server.sendLogMessage(LogLevel::Info, QStringLiteral("conformance"),
                                             QStringLiteral("Logged by test_logging_tool"));
                       return ToolResult::text(QStringLiteral("Logged."));
                   });
    // 2026-07-28's server-stateless calls it while listening for tools/list_changed.
    server.addTool(tool(QStringLiteral("test_trigger_tool_change"),
                        QStringLiteral("Adds or removes test_dynamic_tool.")),
                   [&server](const QJsonObject &) {
                       const QString name = QStringLiteral("test_dynamic_tool");
                       if (!server.removeTool(name)) {
                           server.addTool(tool(name, QStringLiteral("Added by a test.")),
                                          [](const QJsonObject &) { return ToolResult(); });
                       }
                       return ToolResult::text(QStringLiteral("Tool list changed."));
                   });
    server.addTool(schema2020Tool(),
                   [](const QJsonObject &) { return ToolResult::text(QStringLiteral("ok")); });
    server.addTool(tool(QStringLiteral("test_error_handling"), QStringLiteral("Always fails.")),
                   [](const QJsonObject &) {
                       return ToolResult::error(
                               QStringLiteral("This tool intentionally returns an error for "
                                              "testing"));
                   });
    server.addAsyncTool(tool(QStringLiteral("test_tool_with_progress"),
                             QStringLiteral("Reports progress 0, 50 and 100 of 100.")),
                        [](const ToolCall &call) {
                            call.reportProgress(0, 100);
                            QTimer::singleShot(50, [call] {
                                call.reportProgress(50, 100);
                                QTimer::singleShot(50, [call] {
                                    call.reportProgress(100, 100);
                                    call.finish(
                                            ToolResult::text(QStringLiteral("Progress reported.")));
                                });
                            });
                        });
}

/// @brief Registers the suite's fixture resources.
void addResources(Server &server)
{
    ResourceDefinition text;
    text.uri = QStringLiteral("test://static-text");
    text.name = QStringLiteral("Static text");
    text.mimeType = QStringLiteral("text/plain");
    server.addResource(text, [](const QString &) {
        return ResourceContents::fromText(
                QStringLiteral("This is the content of the static text resource."),
                QStringLiteral("text/plain"));
    });
    ResourceDefinition binary;
    binary.uri = QStringLiteral("test://static-binary");
    binary.name = QStringLiteral("Static binary");
    binary.mimeType = QStringLiteral("image/png");
    server.addResource(binary, [](const QString &) {
        return ResourceContents::fromBlob(tinyPng(), QStringLiteral("image/png"));
    });
    ResourceDefinition watched;
    watched.uri = QStringLiteral("test://watched-resource");
    watched.name = QStringLiteral("Watched");
    watched.mimeType = QStringLiteral("text/plain");
    server.addResource(watched, [](const QString &) {
        return ResourceContents::fromText(QStringLiteral("Watched resource content."),
                                          QStringLiteral("text/plain"));
    });
    ResourceTemplateDefinition data;
    data.uriTemplate = QStringLiteral("test://template/{id}/data");
    data.name = QStringLiteral("Template data");
    data.mimeType = QStringLiteral("application/json");
    server.addResourceTemplate(data, [](const QString &, const QHash<QString, QString> &values) {
        const QString id = values.value(QStringLiteral("id"));
        const QJsonObject o{ { QStringLiteral("id"), id },
                             { QStringLiteral("templateTest"), true },
                             { QStringLiteral("data"), QStringLiteral("Data for ID: ") + id } };
        return Expected<ResourceContents>(ResourceContents::fromText(
                QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)),
                QStringLiteral("application/json")));
    });
}

} // namespace

int main(int argc, char *argv[])
{
    const QCoreApplication app(argc, argv);
    Server server;
    addTools(server);
    addResources(server);
    const QStringList args = QCoreApplication::arguments();
    const auto port = static_cast<quint16>(args.size() > 1 ? args.at(1).toUInt() : 0);
    if (!server.listenHttp(QHostAddress::LocalHost, port)) {
        QTextStream(stderr) << "sonde-conformance-fixture: can't listen on port " << port << '\n';
        return 1;
    }
    QTextStream(stdout) << server.httpUrl().toString() << Qt::endl;
    return QCoreApplication::exec();
}
