/// @file fuzz_http_parser.cpp
/// @brief Fuzzes the HTTP request parser with arbitrary bytes, checking its invariants.

#include "httpparser_p.h"

#include <cstdint>
#include <cstdlib>

namespace {

/// @brief Aborts (so libFuzzer reports the input) if @p condition is false.
void require(bool condition)
{
    if (!condition)
        std::abort();
}

} // namespace

/// @brief libFuzzer entry point: parses @p data as a stream of pipelined requests.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Sonde::Http::ParseLimits limits;
    limits.maxHeaderBytes = 4096; // small limits, so the fuzzer reaches them
    limits.maxBodyBytes = 4096;

    QByteArray buffer(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
    for (int requests = 0; requests < 64; ++requests) {
        const qsizetype before = buffer.size();
        Sonde::Http::Request request;
        int status = 0;
        const auto result = Sonde::Http::parseRequest(&buffer, limits, &request, &status);
        if (result != Sonde::Http::ParseStatus::Complete) {
            require(result != Sonde::Http::ParseStatus::Error || (status >= 400 && status < 500));
            require(buffer.size() == before); // nothing is consumed unless a request completes
            break;
        }
        require(buffer.size() < before); // a complete request always consumes input
        require(request.body.size() <= limits.maxBodyBytes);
        require(request.method == request.method.toUpper());
    }

    // Fed a byte at a time with a ParseState, the first request parses as it does whole
    // (design 0074: the resumed parse must not differ).
    {
        QByteArray whole(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
        Sonde::Http::Request expected;
        int expectedStatus = 0;
        const auto expectedResult =
                Sonde::Http::parseRequest(&whole, limits, &expected, &expectedStatus);
        QByteArray growing;
        Sonde::Http::ParseState state;
        Sonde::Http::Request request;
        int status = 0;
        auto result = Sonde::Http::ParseStatus::Incomplete;
        for (size_t i = 0; i < size && result == Sonde::Http::ParseStatus::Incomplete; ++i) {
            growing.append(static_cast<char>(data[i]));
            result = Sonde::Http::parseRequest(&growing, limits, &request, &status, &state);
        }
        if (result == Sonde::Http::ParseStatus::Complete) {
            // Whole, the buffer may be over the size cap that its first request is under.
            if (expectedResult == Sonde::Http::ParseStatus::Error) {
                require(expectedStatus == 413);
            } else {
                require(expectedResult == Sonde::Http::ParseStatus::Complete);
                require(request.body == expected.body && request.method == expected.method);
            }
        } else if (result == Sonde::Http::ParseStatus::Incomplete) {
            require(expectedResult == Sonde::Http::ParseStatus::Incomplete);
        }
        // An error may come earlier when fed slowly: a request that is complete in the whole
        // buffer can't be cut short, but one that is malformed is malformed either way.
    }

    // The chunk decoder on its own, from every offset in a short prefix.
    const QByteArray raw(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
    for (qsizetype from = 0; from < qMin<qsizetype>(raw.size(), 8); ++from) {
        QByteArray out;
        const qsizetype used = Sonde::Http::decodeChunked(raw, from, 1024, &out);
        require(used >= -1 && used <= raw.size() - from);
        require(out.size() <= 1024);
    }

    (void)Sonde::Http::bearerTokenMatches(raw, raw.left(raw.size() / 2));
    return 0;
}
