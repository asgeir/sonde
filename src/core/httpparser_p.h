#pragma once

/// @file httpparser_p.h
/// @brief HTTP/1.1 request parsing for the HTTP transport. Internal; split out
///        from the transport so it can be unit-tested and fuzzed without sockets.

#include <QtCore/QByteArray>
#include <QtCore/QHash>

namespace Sonde::Http {

/// @brief A parsed HTTP request.
struct Request
{
    QByteArray method; ///< Upper-cased method, e.g. "POST".
    QByteArray target; ///< Request target including any query string.
    QByteArray path; ///< Target without the query string.
    QByteArray version; ///< HTTP version, e.g. "HTTP/1.1".
    QHash<QByteArray, QByteArray> headers; ///< Header fields; names lower-cased.
    QByteArray body; ///< Decoded body.
    bool keepAlive = true; ///< Whether the connection stays open after the response.

    /// @brief A header value by lower-case name (empty if absent).
    QByteArray header(const char *name) const { return headers.value(QByteArray(name)); }
};

/// @brief Size limits applied while parsing.
struct ParseLimits
{
    qsizetype maxHeaderBytes = qsizetype{ 64 } * 1024; ///< Request line and headers (431 beyond).
    qsizetype maxBodyBytes = qsizetype{ 4 } * 1024 * 1024; ///< Decoded body (413 beyond).
};

/// @brief Result of trying to parse a request from the front of a buffer.
enum class ParseStatus {
    Incomplete, ///< More data is needed.
    Complete, ///< A request was parsed and removed from the buffer.
    Error, ///< The data is malformed or too large; respond with the given status and close.
};

/// @brief How far a request that hasn't arrived whole was parsed, so that the next read
///        resumes there instead of starting again (design 0074). One per connection.
struct ParseState
{
    qsizetype scanned = 0; ///< Bytes searched for the end of the head so far.
    qsizetype bodyStart = -1; ///< Where the body starts, once the head was parsed.
    Request request; ///< The head, once parsed, and a chunked body decoded so far.
    bool chunked = false; ///< Whether the body is chunked.
    qsizetype nextChunk = 0; ///< Where the next chunk's size line starts, when chunked.
};

/// @brief Parses one request from the front of @p buffer, and removes it when complete.
/// @param buffer Received bytes.
/// @param limits Size limits.
/// @param request Receives the request.
/// @param errorStatus Receives the HTTP status to respond with on ParseStatus::Error.
/// @param state Where an earlier call on the same buffer left off, or null to parse from
///        the start. Reset when the call returns Complete or Error. Only bytes appended to
///        @p buffer since that call may differ.
ParseStatus parseRequest(QByteArray *buffer, const ParseLimits &limits, Request *request,
                         int *errorStatus, ParseState *state = nullptr);

/// @brief Parses the request line and headers. @return False if the request line is malformed.
bool parseHead(const QByteArray &head, Request *request);

/// @brief Decodes a chunked body that starts at @p from in @p buffer.
/// @return The number of bytes used (counted from @p from), 0 if more data is
///         needed, or -1 if the body is malformed or larger than @p maxBody.
qsizetype decodeChunked(const QByteArray &buffer, qsizetype from, qsizetype maxBody,
                        QByteArray *out);

/// @brief Decodes the chunks of a chunked body that are complete in @p buffer, from
///        @p *pos, appending their data to @p out and moving @p *pos past them.
/// @return 1 once the last chunk and trailers are read (@p *pos is then after them), 0 if
///         more data is needed, or -1 if the body is malformed or larger than @p maxBody.
int decodeChunks(const QByteArray &buffer, qsizetype *pos, qsizetype maxBody, QByteArray *out);

/// @brief The reason phrase of an HTTP status code, e.g. "Not Found".
QByteArray reasonPhrase(int status);

/// @brief Whether an Authorization header carries `Bearer <token>`.
///
/// Compares in time that depends only on the lengths, not on how much of the
/// token matches, so the token can't be guessed byte by byte from timing.
bool bearerTokenMatches(const QByteArray &authorization, const QByteArray &token);

} // namespace Sonde::Http
