/// @file types.cpp
/// @brief Implementation of the value types in types.h.

#include <sonde/types.h>

#include <QtCore/QJsonDocument>

#include <array>

namespace Sonde {

namespace {

/// @brief The structured content's field for what a tool says beyond its data.
constexpr QLatin1StringView kMessageKey("$message");

} // namespace

/// @brief Wire names of the log levels, indexed by LogLevel.
constexpr std::array<const char *, 8> kLevelNames{
    "debug", "info", "notice", "warning", "error", "critical", "alert", "emergency",
};

QString logLevelName(LogLevel level)
{
    return QString::fromLatin1(kLevelNames.at(static_cast<std::size_t>(level)));
}

std::optional<LogLevel> logLevelFromName(QStringView name)
{
    int level = 0;
    for (const char *candidate : kLevelNames) {
        if (name.compare(QLatin1StringView(candidate), Qt::CaseInsensitive) == 0)
            return static_cast<LogLevel>(level);
        ++level;
    }
    return std::nullopt;
}

QStringList logLevelNames()
{
    QStringList names;
    for (const char *n : kLevelNames)
        names << QString::fromLatin1(n);
    return names;
}

/// @brief Names of the tool profiles, indexed by ToolProfile.
constexpr std::array<const char *, 3> kProfileNames{ "monitor", "observe", "full" };

QString toolProfileName(ToolProfile profile)
{
    return QString::fromLatin1(kProfileNames.at(static_cast<std::size_t>(profile)));
}

std::optional<ToolProfile> toolProfileFromName(QStringView name)
{
    for (std::size_t i = 0; i < kProfileNames.size(); ++i) {
        if (name.compare(QLatin1StringView(kProfileNames.at(i)), Qt::CaseInsensitive) == 0)
            return static_cast<ToolProfile>(i);
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------

QJsonObject ToolDefinition::toJson() const
{
    QJsonObject o{ { QStringLiteral("name"), name } };
    if (!title.isEmpty())
        o.insert(QStringLiteral("title"), title);
    if (!description.isEmpty())
        o.insert(QStringLiteral("description"), description);
    QJsonObject schema = inputSchema;
    if (!schema.contains(QStringLiteral("type")))
        schema.insert(QStringLiteral("type"), QStringLiteral("object"));
    o.insert(QStringLiteral("inputSchema"), schema);
    if (!outputSchema.isEmpty()) {
        // Every structured result may carry `$message` (design 0040), so a strict
        // schema must allow it.
        QJsonObject output = outputSchema;
        QJsonObject properties = output.value(QStringLiteral("properties")).toObject();
        if (!properties.contains(kMessageKey)) {
            properties.insert(kMessageKey,
                              QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") } });
            output.insert(QStringLiteral("properties"), properties);
        }
        o.insert(QStringLiteral("outputSchema"), output);
    }
    if (!annotations.isEmpty())
        o.insert(QStringLiteral("annotations"), annotations);
    return o;
}

/// @brief ToolResult's implicitly shared contents.
class ToolResultData : public QSharedData
{
public:
    QJsonArray content; ///< Content blocks in order.
    QJsonObject structured; ///< structuredContent, omitted when empty.
    QString message; ///< setMessage(): the `$message` field.
    bool isError = false; ///< Whether isError is reported.
};

namespace {

/// @brief A result as sent: with structured content (or a message), the text
///        blocks are folded into `$message` and replaced by one text block of the
///        structured content as compact JSON (design 0040).
struct Sent
{
    QJsonArray content; ///< The content blocks as sent.
    QJsonObject structured; ///< The structured content as sent, `$message` included.
};

/// @brief @p structured as compact JSON, with `$message` first when there is one: a model
///        reads it before the data, however the other keys sort (design 0040).
QString messageFirst(const QJsonObject &structured)
{
    QJsonObject rest = structured;
    const QJsonValue message = rest.take(kMessageKey);
    QString data = QString::fromUtf8(QJsonDocument(rest).toJson(QJsonDocument::Compact));
    if (message.isUndefined())
        return data;
    const QString head = QStringLiteral("{\"$message\":")
            + QString::fromUtf8(QJsonDocument(QJsonArray{ message }).toJson(QJsonDocument::Compact))
                      .mid(1)
                      .chopped(1);
    return rest.isEmpty() ? head + u'}' : head + u',' + data.mid(1);
}

/// @brief @p d as sent (see Sent).
Sent sent(const ToolResultData &d)
{
    if (d.structured.isEmpty() && d.message.isEmpty())
        return { d.content, { } };
    QJsonObject structured = d.structured;
    QStringList message;
    if (!d.message.isEmpty()) {
        message << d.message;
    } else if (structured.value(kMessageKey).isString()) {
        message << structured.value(kMessageKey).toString();
    }
    QJsonArray others;
    for (const auto &v : d.content) {
        const QJsonObject block = v.toObject();
        if (block.value(QStringLiteral("type")).toString() != QLatin1StringView("text")) {
            others.append(block);
            continue;
        }
        const QString text = block.value(QStringLiteral("text")).toString();
        // Text that is the structured content itself says nothing new.
        const QJsonDocument parsed = QJsonDocument::fromJson(text.toUtf8());
        if (text.isEmpty() || (parsed.isObject() && parsed.object() == d.structured))
            continue;
        message << text;
    }
    if (!message.isEmpty())
        structured.insert(kMessageKey, message.join(QLatin1Char('\n')));
    QJsonArray content{ QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                     { QStringLiteral("text"), messageFirst(structured) } } };
    for (const auto &block : std::as_const(others))
        content.append(block);
    return { content, structured };
}

} // namespace

ToolResult::ToolResult() : d(new ToolResultData) { }
ToolResult::ToolResult(const ToolResult &other) = default;
ToolResult &ToolResult::operator=(const ToolResult &other) = default;
ToolResult::~ToolResult() = default;

bool ToolResult::isError() const
{
    return d->isError;
}

QJsonArray ToolResult::content() const
{
    return sent(*d).content;
}

QJsonObject ToolResult::structuredContent() const
{
    return sent(*d).structured;
}

ToolResult ToolResult::text(const QString &text)
{
    return ToolResult().addText(text);
}

ToolResult ToolResult::error(const QString &message)
{
    return ToolResult().addText(message).setError(true);
}

ToolResult ToolResult::image(const QByteArray &data, const QString &mimeType)
{
    return ToolResult().addImage(data, mimeType);
}

ToolResult ToolResult::structured(const QJsonObject &object)
{
    return ToolResult().setStructuredContent(object);
}

ToolResult &ToolResult::addText(const QString &text)
{
    d->content.append(QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                   { QStringLiteral("text"), text } });
    return *this;
}

ToolResult &ToolResult::addImage(const QByteArray &data, const QString &mimeType)
{
    d->content.append(QJsonObject{ { QStringLiteral("type"), QStringLiteral("image") },
                                   { QStringLiteral("data"), QString::fromLatin1(data.toBase64()) },
                                   { QStringLiteral("mimeType"), mimeType } });
    return *this;
}

ToolResult &ToolResult::addContent(const QJsonObject &contentBlock)
{
    d->content.append(contentBlock);
    return *this;
}

ToolResult &ToolResult::setStructuredContent(const QJsonObject &object)
{
    d->structured = object;
    return *this;
}

ToolResult &ToolResult::setMessage(const QString &message)
{
    d->message = message;
    return *this;
}

ToolResult &ToolResult::setError(bool isError)
{
    d->isError = isError;
    return *this;
}

QJsonObject ToolResult::toJson() const
{
    const Sent s = sent(*d);
    QJsonObject o{ { QStringLiteral("content"), s.content } };
    if (!s.structured.isEmpty())
        o.insert(QStringLiteral("structuredContent"), s.structured);
    if (d->isError)
        o.insert(QStringLiteral("isError"), true);
    return o;
}

// ---------------------------------------------------------------------------

QJsonObject ResourceDefinition::toJson() const
{
    QJsonObject o{ { QStringLiteral("uri"), uri },
                   { QStringLiteral("name"), name.isEmpty() ? uri : name } };
    if (!title.isEmpty())
        o.insert(QStringLiteral("title"), title);
    if (!description.isEmpty())
        o.insert(QStringLiteral("description"), description);
    if (!mimeType.isEmpty())
        o.insert(QStringLiteral("mimeType"), mimeType);
    return o;
}

QJsonObject ResourceTemplateDefinition::toJson() const
{
    QJsonObject o{ { QStringLiteral("uriTemplate"), uriTemplate },
                   { QStringLiteral("name"), name.isEmpty() ? uriTemplate : name } };
    if (!title.isEmpty())
        o.insert(QStringLiteral("title"), title);
    if (!description.isEmpty())
        o.insert(QStringLiteral("description"), description);
    if (!mimeType.isEmpty())
        o.insert(QStringLiteral("mimeType"), mimeType);
    return o;
}

ResourceContents ResourceContents::fromText(const QString &text, const QString &mimeType)
{
    ResourceContents c;
    c.text = text;
    c.mimeType = mimeType;
    return c;
}

ResourceContents ResourceContents::fromBlob(const QByteArray &data, const QString &mimeType)
{
    ResourceContents c;
    c.blob = data;
    c.mimeType = mimeType;
    c.isBinary = true;
    return c;
}

// ---------------------------------------------------------------------------

QJsonObject Event::toJson() const
{
    QJsonObject o{
        { QStringLiteral("sequence"), static_cast<qint64>(sequence) },
        { QStringLiteral("timestamp"), timestamp.toString(Qt::ISODateWithMs) },
        { QStringLiteral("source"), source },
        { QStringLiteral("level"), logLevelName(level) },
        { QStringLiteral("message"), message },
    };
    if (!category.isEmpty())
        o.insert(QStringLiteral("category"), category);
    if (!data.isEmpty())
        o.insert(QStringLiteral("data"), data);
    return o;
}

QString Event::toLine() const
{
    QString where = source;
    if (!category.isEmpty())
        where += QLatin1Char('[') + category + QLatin1Char(']');
    QString line = QStringLiteral("#%1 %2 %3 %4: %5")
                           .arg(sequence)
                           .arg(timestamp.toString(QStringLiteral("HH:mm:ss.zzz")),
                                logLevelName(level), where, message);
    if (!data.isEmpty()) {
        // Lists of objects, such as a stall's stack samples, are summarised: the message
        // says what they hold, and toJson() has them in full.
        QJsonObject shown = data;
        for (auto it = shown.begin(); it != shown.end(); ++it) {
            const QJsonArray list = it.value().toArray();
            if (it.value().isArray() && !list.isEmpty() && list.first().isObject())
                it.value() = QStringLiteral("(%1 items)").arg(list.size());
        }
        line += QLatin1Char(' ')
                + QString::fromUtf8(QJsonDocument(shown).toJson(QJsonDocument::Compact));
    }
    return line;
}

} // namespace Sonde
