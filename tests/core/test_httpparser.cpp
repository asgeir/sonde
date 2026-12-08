// The HTTP request parser and token check (httpparser_p.h), tested directly.

#include "httpparser_p.h"

#include <gtest/gtest.h>

using namespace Sonde::Http;

namespace {

/// @brief Parses @p data with @p limits; returns the status and fills @p req / @p error.
ParseStatus parse(QByteArray data, Request *req, int *error = nullptr, ParseLimits limits = { })
{
    int status = 0;
    const ParseStatus result = parseRequest(&data, limits, req, &status);
    if (error)
        *error = status;
    return result;
}

} // namespace

TEST(HttpParser, SizedBodyAndPipelining)
{
    QByteArray buffer = "POST /mcp?x=1 HTTP/1.1\r\nContent-Length: 3\r\nX-A:  b \r\n\r\nabcGET / "
                        "HTTP/1.1\r\n\r\n";
    Request req;
    int error = 0;
    ASSERT_EQ(parseRequest(&buffer, { }, &req, &error), ParseStatus::Complete);
    EXPECT_EQ(req.method, "POST");
    EXPECT_EQ(req.path, "/mcp");
    EXPECT_EQ(req.target, "/mcp?x=1");
    EXPECT_EQ(req.body, "abc");
    EXPECT_EQ(req.header("x-a"), "b");
    EXPECT_TRUE(req.keepAlive);
    EXPECT_EQ(buffer, "GET / HTTP/1.1\r\n\r\n"); // the next request stays in the buffer

    Request next;
    ASSERT_EQ(parseRequest(&buffer, { }, &next, &error), ParseStatus::Complete);
    EXPECT_EQ(next.method, "GET");
    EXPECT_TRUE(buffer.isEmpty());
}

TEST(HttpParser, IncompleteInput)
{
    Request req;
    EXPECT_EQ(parse("POST /mcp HTTP/1.1\r\nContent-Le", &req), ParseStatus::Incomplete);
    EXPECT_EQ(parse("POST /mcp HTTP/1.1\r\nContent-Length: 10\r\n\r\nabc", &req),
              ParseStatus::Incomplete);
    EXPECT_EQ(parse("POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nab", &req),
              ParseStatus::Incomplete);
    EXPECT_EQ(
            parse("POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nX-T: 1\r\n", &req),
            ParseStatus::Incomplete);
}

TEST(HttpParser, Errors)
{
    Request req;
    int error = 0;
    EXPECT_EQ(parse("NONSENSE\r\n\r\n", &req, &error), ParseStatus::Error);
    EXPECT_EQ(error, 400);
    EXPECT_EQ(parse("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", &req, &error),
              ParseStatus::Error);
    EXPECT_EQ(error, 413);
    EXPECT_EQ(parse("POST / HTTP/1.1\r\nContent-Length: 1x\r\n\r\n", &req, &error),
              ParseStatus::Error);
    EXPECT_EQ(error, 413);

    ParseLimits small;
    small.maxBodyBytes = 4;
    EXPECT_EQ(parse("POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello", &req, &error, small),
              ParseStatus::Error);
    EXPECT_EQ(error, 413);
    small.maxHeaderBytes = 16;
    EXPECT_EQ(parse("GET /a-very-long-target HTTP/1.1\r\n\r\n", &req, &error, small),
              ParseStatus::Error);
    EXPECT_EQ(error, 431);
}

TEST(HttpParser, BufferIsCappedEvenWithoutAHeaderEnd)
{
    // Data that can never become a valid request must not be buffered forever.
    ParseLimits limits;
    limits.maxHeaderBytes = 1024;
    limits.maxBodyBytes = 1024;
    Request req;
    int error = 0;
    // An endless chunk-size line (no CRLF ever arrives).
    const QByteArray endless =
            "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n" + QByteArray(8000, 'f');
    EXPECT_EQ(parse(endless, &req, &error, limits), ParseStatus::Error);
    EXPECT_EQ(error, 413);
}

TEST(HttpParser, Chunked)
{
    Request req;
    ASSERT_EQ(parse("POST / HTTP/1.1\r\nTransfer-Encoding: "
                    "chunked\r\n\r\n3;ext=1\r\nabc\r\n2\r\nde\r\n0\r\n\r\n",
                    &req),
              ParseStatus::Complete);
    EXPECT_EQ(req.body, "abcde");
    ASSERT_EQ(parse("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nz\r\n0\r\nX-T: "
                    "1\r\n\r\n",
                    &req),
              ParseStatus::Complete);
    EXPECT_EQ(req.body, "z");

    int error = 0;
    // Chunk data not followed by CRLF.
    EXPECT_EQ(parse("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabcXY0\r\n\r\n",
                    &req, &error),
              ParseStatus::Error);
    EXPECT_EQ(error, 400);
    // Not hexadecimal, negative, and too large for the limit.
    EXPECT_EQ(parse("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", &req, &error),
              ParseStatus::Error);
    EXPECT_EQ(parse("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n-1\r\n", &req, &error),
              ParseStatus::Error);
    QByteArray out;
    EXPECT_EQ(decodeChunked("1\r\nx\r\n7fffffffffffffff\r\n", 0, 1024, &out), -1);
}

TEST(HttpParser, AResumedParseReadsEachChunkOnce)
{
    // A chunked body arriving a byte at a time: with a ParseState, each call decodes only
    // what arrived since the last one (design 0074), and the result is the same.
    const QByteArray request =
            "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"
            "3\r\nabc\r\n2;x=y\r\nde\r\n0\r\nX-T: 1\r\n\r\nGET / HTTP/1.1\r\n\r\n";
    QByteArray buffer;
    ParseState state;
    Request req;
    int error = 0;
    qsizetype completeAt = -1;
    for (qsizetype i = 0; i < request.size() && completeAt < 0; ++i) {
        buffer.append(request.at(i));
        const ParseStatus status = parseRequest(&buffer, { }, &req, &error, &state);
        ASSERT_NE(status, ParseStatus::Error) << "at byte " << i;
        if (status == ParseStatus::Complete) {
            completeAt = i;
        } else if (state.bodyStart >= 0) {
            // Never behind a chunk that has arrived whole.
            EXPECT_LE(state.nextChunk, buffer.size());
            EXPECT_GE(state.nextChunk, state.bodyStart);
        }
    }
    ASSERT_GE(completeAt, 0);
    EXPECT_EQ(req.method, "POST");
    EXPECT_EQ(req.body, "abcde");
    EXPECT_TRUE(buffer.isEmpty()); // the GET hasn't been added yet
    EXPECT_EQ(state.bodyStart, -1); // reset for the next request

    // The state moves on chunk by chunk: once "3\r\nabc\r\n" is in, it is past it.
    QByteArray partial = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\n";
    ParseState st;
    ASSERT_EQ(parseRequest(&partial, { }, &req, &error, &st), ParseStatus::Incomplete);
    EXPECT_EQ(st.request.body, "abc");
    EXPECT_EQ(st.nextChunk, partial.indexOf("2\r\n"));
}

TEST(HttpParser, KeepAliveRules)
{
    Request req;
    ASSERT_EQ(parse("GET / HTTP/1.1\r\nConnection: close\r\n\r\n", &req), ParseStatus::Complete);
    EXPECT_FALSE(req.keepAlive);
    ASSERT_EQ(parse("GET / HTTP/1.0\r\n\r\n", &req), ParseStatus::Complete);
    EXPECT_FALSE(req.keepAlive);
    ASSERT_EQ(parse("GET / HTTP/1.0\r\nConnection: Keep-Alive\r\n\r\n", &req),
              ParseStatus::Complete);
    EXPECT_TRUE(req.keepAlive);
}

TEST(HttpParser, BearerToken)
{
    EXPECT_TRUE(bearerTokenMatches("Bearer s3cret", "s3cret"));
    EXPECT_FALSE(bearerTokenMatches("Bearer s3cre", "s3cret"));
    EXPECT_FALSE(bearerTokenMatches("Bearer s3cretX", "s3cret"));
    EXPECT_FALSE(bearerTokenMatches("Bearer S3cret", "s3cret"));
    EXPECT_FALSE(bearerTokenMatches("", "s3cret"));
    EXPECT_FALSE(bearerTokenMatches("Basic s3cret", "s3cret"));
}

TEST(HttpParser, ReasonPhrases)
{
    EXPECT_EQ(reasonPhrase(408), "Request Timeout");
    EXPECT_EQ(reasonPhrase(503), "Service Unavailable");
    EXPECT_EQ(reasonPhrase(299), "Unknown");
}
