#pragma once

/// @file client.h
/// @brief Calling tools from the command line: `sonde tools`, `describe`, `call` (and
///        `sonde TOOL`) and `session --reset`, over HTTP, a local socket or a container's
///        sonde-bridge (design 0047).

#include "http.h"
#include "stream.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <memory>
#include <optional>

namespace Sonde::Cli {

/// @brief The options given before the command.
struct Options
{
    QString config; ///< `--config`, or empty.
    QString app; ///< `--app`, or empty for the configuration's default (design 0159).
    std::optional<QString> url; ///< `--url`, if given.
    std::optional<QString> token; ///< `--token`, if given.
    QString image; ///< `--image`, or empty.
    QString imageDir; ///< `--image-dir`, or empty (design 0067).
    std::optional<QString> local; ///< `--local`, if given (design 0047).
    std::optional<QString> docker; ///< `--docker`'s CONTAINER, if given (design 0047).
    QString dockerSocket; ///< `--docker`'s SOCKET, or empty.
    QString user; ///< `--user`, with `--docker`, or empty.
    std::optional<int> wait; ///< `--wait`, in seconds, if given.
};

/// @brief Takes the options before the command off the front of @p args. Fails on an option
///        without its value, or a --wait that isn't a number of seconds from 0 to 3600.
///
/// `--docker CONTAINER` may be followed by the SOCKET: the next word is taken as the SOCKET
/// unless it is an option, a command, or has an underscore as a tool's name has (then it is
/// the SOCKET only if a command or a tool's name follows it).
Options takeOptions(QStringList &args, Options options = { });

/// @brief Takes the options anywhere in @p words (the words after a command that calls
///        tools) into @p options, leaving the other words (design 0067).
void takeOptionsAnywhere(QStringList &words, Options &options);

/// @brief Takes the options in @p args before the first word that isn't an option or a
///        flag (`sonde run`'s script) into @p options (design 0067).
void takeOptionsBeforePositional(QStringList &args, Options &options);

/// @brief Where images from tools go: `--image-dir`, else the project's
///        `.sonde/state/images/`, else empty for the working directory (design 0067). Creates
///        the directory.
QString imageDirectory(const Options &options);

/// @brief An MCP client of the server at a URL, whose session is remembered between runs
///        in a per-user directory, so consecutive commands share it (sequence numbers, log
///        levels); or of a server on a local socket or in a container, in a session of its
///        own that ends with the client (design 0047).
class Client
{
public:
    /// @brief A client of @p url, sending @p token if it isn't empty. With
    ///        @p expectedExecutable, a new session first checks that the server is that
    ///        executable's. While nothing listens at the URL, it keeps trying for
    ///        @p waitSeconds (`--wait`). With @p defaultUrl, the URL is the default, chosen
    ///        for want of another: a refusal says so, and names local sockets (design 0136).
    ///        @p local is the local socket the application also listens on, if known: a
    ///        refusal says whether the copy that listened there crashed (design 0139).
    Client(QString url, QString token, std::optional<QString> expectedExecutable,
           int waitSeconds = 0, bool defaultUrl = false, QString local = { });

    /// @brief A client of the server @p target names, over a local socket or a container's
    ///        sonde-bridge.
    explicit Client(const StreamTarget &target);

    /// @brief The server's URL, or an empty string over a socket.
    QString url() const { return m_url; }

    /// @brief Gives up on an answer after @p ms (default: a little over five minutes, for tool
    ///        calls that wait); shell completion uses a second (design 0036).
    void setTimeoutMs(int ms) { m_timeoutMs = ms; }

    /// @brief Whether the session is remembered between runs: over HTTP, not over a socket.
    bool remembersSession() const { return !m_stream; }

    /// @brief The file the session's id is kept in (its directory created).
    QString sessionFile() const;

    /// @brief What the server tells every client when it connects: kept from the session's
    ///        initialize over HTTP; over a socket, from this one's.
    QString instructions();

    /// @brief Sends JSON-RPC @p method with @p params in the remembered session, or a new
    ///        one; fails on an error.
    /// @return The result.
    QJsonObject request(const QString &method, const QJsonObject &params);

private:
    /// @brief An answer to a POST: its status, session and body (JSON, text or nothing).
    struct Answer
    {
        int status = 0; ///< The HTTP status.
        QByteArray session; ///< The Mcp-Session-Id header.
        std::optional<QJsonValue> body; ///< The body: an object, a string, or nothing.
    };

    /// @brief POSTs @p message in @p session (if any); fails if there was no answer, or the
    ///        server wants a token.
    Answer post(const QJsonObject &message, const QByteArray &session = { });

    /// @brief Starts a session, and remembers it.
    QByteArray newSession();

    /// @brief Fails if the server is another build's copy than the expected one; at the
    ///        default URL, says on standard error which application answered (design 0197).
    void checkExecutable(const QByteArray &session);
    /// @brief For a refusal: whether the application crashed (design 0139), and at the
    ///        default URL, where `sonde` looked and the local sockets it found (design 0136).
    [[nodiscard]] QString whereItLooked() const;

    QString m_url; ///< See url().
    QString m_token; ///< The bearer token, or empty.
    int m_timeoutMs = 330'000; ///< See setTimeoutMs().
    std::optional<QString> m_expectedExecutable; ///< The executable the server must be.
    int m_waitSeconds = 0; ///< How long to keep trying while nothing listens at the URL.
    bool m_defaultUrl = false; ///< The URL is the default, for want of another.
    QString m_local; ///< The local socket this checkout's application also listens on, if any.
    std::optional<QDeadlineTimer> m_waitDeadline; ///< When waiting for the URL ends, once begun.
    Http m_http; ///< Makes the requests.
    std::unique_ptr<Stream> m_stream; ///< Over a socket: the session; else nothing.
};

/// @brief The client `sonde` uses with @p options: --url, --local or --docker (only one),
///        $SONDE_URL, $SONDE_LOCAL, this checkout's endpoint.json, or the default.
Client clientFrom(const Options &options);

/// @brief What a tool result gave, once its images are saved.
struct ToolOutput
{
    QStringList lines; ///< The text blocks and "[image saved to ...]" lines, in order.
    QString text; ///< The text blocks, joined by newlines.
    QStringList images; ///< The files the images were saved to.
};

/// @brief Saves the images of tool result @p result to files (the first to @p image, if
///        given, else each to sonde-N in @p imageDir, or the working directory if it is
///        empty, with N one more than the highest there), and collects its text.
ToolOutput saveToolOutput(const QJsonObject &result, const QString &image, const QString &imageDir);

/// @brief saveToolOutput(), the first image to `--image` in @p options, if given, and the
///        others to imageDirectory(), which is looked up, and made, only if there are any.
ToolOutput saveToolOutput(const QJsonObject &result, const Options &options);

/// @brief A file name in @p dir (the working directory if empty) for an image, or a
///        resource's binary contents (design 0112), no earlier call saved there:
///        sonde-N.@p ext with N one more than the highest there, of any extension. Reusing a
///        name would let a viewer that caches by path show an old image (design 0067).
QString freeImagePath(const QString &dir, const QString &ext);

/// @brief @p path as the reply shows it: relative to the working directory when the file
///        is below it, absolute otherwise (design 0067).
QString shownPath(const QString &path);

/// @brief Whether tool result @p result says a condition was not met: `"met": false` in its
///        structured content (design 0035).
bool notMet(const QJsonObject &result);

/// @brief The fields of structured content @p fields, without `$message`, that `sonde TOOL`
///        prints after the message (design 0106): those that say something the message
///        doesn't. With a message, a field is left out when it is empty (`[]`, `{}`, `""`
///        or `null`) or a string the message contains; with none, every field is kept.
QJsonObject fieldsToPrint(QJsonObject fields);

/// @brief `sonde tools`, `describe`, `call` and `session`, with the arguments after the
///        command in @p rest. @p shortcut: `call` was typed as `sonde TOOL`, which errors
///        name rather than `sonde call`.
void toolsCommand(const Options &options, const QString &command, const QStringList &rest,
                  bool shortcut = false);

/// @brief `sonde settle` (design 0179): state_wait with "still", from @p rest's --ms and
///        --timeout.
void settleCommand(const Options &options, const QStringList &rest);

} // namespace Sonde::Cli
