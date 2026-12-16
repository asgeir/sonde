#pragma once

/// @file types.h
/// @brief Value types shared by the Sonde API: tool definitions and results,
///        asynchronous tool-call handles, resources, log levels and events.

#include <sonde/expected.h>
#include <sonde/global.h>
#include <sonde/log.h>

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QSharedDataPointer>
#include <QtCore/QString>

#include <functional>
#include <memory>
#include <optional>

QT_BEGIN_NAMESPACE
class QObject;
QT_END_NAMESPACE

/// @brief Embeddable Model Context Protocol server for Qt applications.
namespace Sonde {

class Server;

// LogLevel is in <sonde/log.h>, which has no Qt types (design 0102).

/// @brief The MCP wire name of @p level, e.g. "warning".
SONDE_CORE_EXPORT QString logLevelName(LogLevel level);
/// @brief Parses an MCP level name (case-insensitive).
/// @return The level, or std::nullopt for an unknown name.
SONDE_CORE_EXPORT std::optional<LogLevel> logLevelFromName(QStringView name);
/// @brief All level names, lowest severity first.
SONDE_CORE_EXPORT QStringList logLevelNames();

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

/// @brief What a session may do to the application (design 0081). Each profile includes
///        the ones before it; a listener has one, and its sessions get it.
enum class ToolProfile {
    /// @brief Cheap reads of what the application publishes or exposes: its events,
    ///        marks, status and object properties.
    Monitor,
    /// @brief Reads that change nothing, whatever they cost: screenshots, tree walks,
    ///        signal hooks, stack samples on demand.
    Observe,
    /// @brief Every installed tool. The default.
    Full,
};

/// @brief The name of @p profile: "monitor", "observe" or "full".
SONDE_CORE_EXPORT QString toolProfileName(ToolProfile profile);
/// @brief Parses a profile name (case-insensitive).
/// @return The profile, or std::nullopt for an unknown name.
SONDE_CORE_EXPORT std::optional<ToolProfile> toolProfileFromName(QStringView name);

/// @brief Describes a tool as advertised in tools/list.
struct SONDE_CORE_EXPORT ToolDefinition
{
    QString name; ///< Unique name, characters [A-Za-z0-9_.-].
    QString title; ///< Optional human-readable title.
    QString description; ///< What the model reads to decide when to use the tool.
    QJsonObject inputSchema; ///< JSON Schema of the arguments; empty means {"type":"object"}.
    QJsonObject outputSchema; ///< Optional JSON Schema of structuredContent.
    QJsonObject annotations; ///< Optional hints (readOnlyHint, destructiveHint, ...).
    /// @brief The lowest profile that lists the tool (design 0081). Without it, a tool
    ///        whose readOnlyHint is true is ToolProfile::Observe, and any other
    ///        ToolProfile::Full: only the application can say a tool is cheap enough for
    ///        ToolProfile::Monitor. Since 1.15.
    std::optional<ToolProfile> profile;

    /// @brief The definition as a tools/list entry.
    QJsonObject toJson() const;
};

class ToolResultData;

/// @brief The result of a tools/call: content blocks, optional structured
///        content, and an error flag.
///
/// A result with structured content has one source: Sonde writes its text block
/// from the structured content, as compact JSON, because a client may give the
/// model either. What a tool has to say beyond its data (a hint, a note, a
/// summary) goes into the structured content as the `$message` field, with
/// setMessage(). Image and other non-text blocks are kept.
///
/// Builder methods return a reference so results can be chained:
/// @code
/// return ToolResult::structured({{"count", 3}}).setMessage("3 items; the first is new.");
/// @endcode
///
/// Text blocks added beside structured content (the 1.0 way,
/// `ToolResult::text("...").setStructuredContent(...)`) are deprecated: Sonde moves
/// their text into `$message`, after any message set, so nothing is lost.
class SONDE_CORE_EXPORT ToolResult
{
public:
    /// @brief An empty, successful result.
    ToolResult();
    /// @brief Shares @p other's contents (copied when either changes). There are no move
    ///        operations on purpose: a move would leave @p other without contents, and
    ///        sharing costs only a reference count.
    ToolResult(const ToolResult &other);
    /// @brief Shares @p other's contents (copied when either changes).
    ToolResult &operator=(const ToolResult &other);
    /// @brief Destroys the result.
    ~ToolResult();

    /// @brief A result with a single text block.
    static ToolResult text(const QString &text);
    /// @brief A failed result (isError) with an explanatory text block.
    static ToolResult error(const QString &message);
    /// @brief A result with a single image block.
    /// @param data Raw (not base64-encoded) image bytes, e.g. PNG data.
    /// @param mimeType The image type, e.g. "image/png".
    static ToolResult image(const QByteArray &data, const QString &mimeType);
    /// @brief A result whose structuredContent is @p object. Its text block is the
    ///        same object as JSON, for clients that ignore structured content.
    static ToolResult structured(const QJsonObject &object);

    /// @brief Appends a text block.
    ToolResult &addText(const QString &text);
    /// @brief Appends an image block from raw bytes (encoded to base64 here).
    ToolResult &addImage(const QByteArray &data, const QString &mimeType);
    /// @brief Appends an arbitrary MCP content block (e.g. an embedded resource).
    ToolResult &addContent(const QJsonObject &contentBlock);
    /// @brief Sets the structuredContent object.
    ToolResult &setStructuredContent(const QJsonObject &object);
    /// @brief Sets what the tool says beyond its data: the `$message` field of the
    ///        structured content (which this creates, if there is none).
    /// @since 1.4
    ToolResult &setMessage(const QString &message);
    /// @brief Marks the result as a tool error (or clears the mark).
    ToolResult &setError(bool isError = true);

    /// @brief Whether the result is marked as an error.
    bool isError() const;
    /// @brief The content blocks, as sent: with structured content, a text block of
    ///        it as JSON, then the non-text blocks.
    QJsonArray content() const;
    /// @brief The structured content as sent, `$message` included; empty if none.
    /// @since 1.4
    QJsonObject structuredContent() const;
    /// @brief The result as a tools/call result object.
    QJsonObject toJson() const;

private:
    QSharedDataPointer<ToolResultData> d; ///< Implicitly shared contents.
};

class ToolCallPrivate;

/// @brief Handle for an in-flight tools/call, used by asynchronous tools.
///
/// The handle is cheap to copy; all copies refer to the same call. The call
/// is answered once finish() (or fail()) is called on any copy. If every copy
/// is destroyed without finishing, the client receives an error result, so a
/// forgotten call never hangs the client.
///
/// Thread safety: every function may be called from any thread, and copies
/// may be used and destroyed on different threads. The reply and progress
/// notifications are always sent from the server's thread (posted there when
/// you call from another one), and onCancelled() callbacks run on the
/// server's thread. context() lives on the server's thread too, so only use it
/// as a parent or connection context there. If the server is destroyed first,
/// finish() and reportProgress() do nothing.
class SONDE_CORE_EXPORT ToolCall
{
public:
    /// @brief An invalid handle; every operation on it is a no-op.
    ToolCall() = default;

    /// @brief Whether the handle refers to a call.
    bool isValid() const { return d != nullptr; }
    /// @brief Name of the tool being called.
    QString toolName() const;
    /// @brief The call's arguments (already checked against the input schema).
    QJsonObject arguments() const;
    /// @brief Id of the MCP session that made the call.
    QString sessionId() const;
    /// @brief The profile of the session that made the call (design 0081). Since 1.15.
    ToolProfile profile() const;

    /// @brief Whether the call has been answered or cancelled (true for invalid handles).
    bool isFinished() const;
    /// @brief Whether the client cancelled the call or went away.
    bool isCancelled() const;

    /// @brief Answers the call. Later calls are ignored.
    void finish(const ToolResult &result) const;
    /// @brief Answers the call with ToolResult::error(@p message).
    void fail(const QString &message) const { finish(ToolResult::error(message)); }

    /// @brief Sends notifications/progress if the client asked for progress.
    /// @param progress Progress so far.
    /// @param total Total amount of work, or a negative value if unknown.
    /// @param message Optional human-readable status.
    void reportProgress(double progress, double total = -1, const QString &message = { }) const;

    /// @brief Registers @p callback to run when the client cancels the request
    ///        or disconnects. Ignored once the call has finished.
    void onCancelled(std::function<void()> callback) const;

    /// @brief A QObject that lives exactly as long as the call is in flight.
    ///
    /// Use it as the parent of timers or as the context object of connections
    /// so they are cleaned up automatically when the call ends.
    QObject *context() const;

private:
    friend class ServerPrivate;
    /// @brief Wraps the shared call state (created by the server).
    explicit ToolCall(std::shared_ptr<ToolCallPrivate> state) : d(std::move(state)) { }
    std::shared_ptr<ToolCallPrivate> d; ///< Shared call state.
};

/// @brief Handler of a synchronous tool: arguments in, result out.
using ToolHandler = std::function<ToolResult(const QJsonObject &arguments)>;
/// @brief Handler of an asynchronous tool; answer via ToolCall::finish().
using AsyncToolHandler = std::function<void(const ToolCall &call)>;

// ---------------------------------------------------------------------------
// Resources
// ---------------------------------------------------------------------------

/// @brief Describes a resource as advertised in resources/list.
struct SONDE_CORE_EXPORT ResourceDefinition
{
    QString uri; ///< Unique URI, e.g. "app://config".
    QString name; ///< Short name; defaults to the URI.
    QString title; ///< Optional human-readable title.
    QString description; ///< Optional description.
    QString mimeType; ///< Default MIME type of the contents.

    /// @brief The definition as a resources/list entry.
    QJsonObject toJson() const;
};

/// @brief Contents returned by a ResourceReader: text or binary data.
struct SONDE_CORE_EXPORT ResourceContents
{
    QString mimeType; ///< MIME type; empty falls back to the definition's.
    QString text; ///< Text contents, used when !isBinary.
    QByteArray blob; ///< Raw bytes, used when isBinary (base64-encoded on the wire).
    bool isBinary = false; ///< Whether blob rather than text holds the contents.

    /// @brief Text contents.
    static ResourceContents fromText(const QString &text,
                                     const QString &mimeType = QStringLiteral("text/plain"));
    /// @brief Binary contents.
    static ResourceContents fromBlob(const QByteArray &data, const QString &mimeType);
};

/// @brief Produces a resource's contents when a client reads it.
using ResourceReader = std::function<ResourceContents(const QString &uri)>;

/// @brief Describes a resource template as advertised in resources/templates/list
///        (design 0111).
///
/// A template stands for many resources, one per value of its variables:
/// `app://orders/{id}` for `app://orders/1042`. Only two forms of RFC 6570 are supported:
/// `{name}` matches one or more characters up to the next `/`, `?` or `#`, and `{+name}`
/// one or more of any, slashes included. A template has at least one variable, at most
/// one `{+name}`, literal text between two variables, and each name once.
struct SONDE_CORE_EXPORT ResourceTemplateDefinition
{
    QString uriTemplate; ///< The template, e.g. "app://orders/{id}".
    QString name; ///< Short name; defaults to the template.
    QString title; ///< Optional human-readable title.
    QString description; ///< Optional description: say where the values come from.
    QString mimeType; ///< MIME type of every resource it stands for, if they share one.

    /// @brief The definition as a resources/templates/list entry.
    QJsonObject toJson() const;
};

/// @brief Produces the contents of a resource read through a template.
///
/// @p uri is the URI read, and @p values its variables' values, percent-decoded, by name.
/// Decoded, a value may hold any character, a `{name}` one included: `%2F` is a `/`, as
/// `../../etc` is `..%2F..%2Fetc`. Check a value before building a path or a query from it.
/// Return an error for a resource that doesn't exist: the client gets "Resource not found"
/// with the error's message, so say why ("no order 1042; the newest is 1041").
using ResourceTemplateReader = std::function<Expected<ResourceContents>(
        const QString &uri, const QHash<QString, QString> &values)>;

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------

/// @brief One entry of an event stream (see EventSource).
struct SONDE_CORE_EXPORT Event
{
    quint64 sequence = 0; ///< Assigned by the server; increases monotonically.
    QDateTime timestamp; ///< When the event happened.
    QString source; ///< EventSource::name() of the producer.
    LogLevel level = LogLevel::Info; ///< Severity.
    QString category; ///< Optional sub-category, e.g. a Qt logging category.
    QString message; ///< Human-readable message.
    QJsonObject data; ///< Extra source-specific fields.

    /// @brief The event as JSON (used for log notifications).
    QJsonObject toJson() const;
    /// @brief The event as text: "#seq time level source[category]: message {data}". Lists
    ///        of objects in data, such as a stall's stack samples, are summarised as
    ///        "(N items)"; toJson() has them in full. The message may span lines.
    QString toLine() const;
};

} // namespace Sonde
