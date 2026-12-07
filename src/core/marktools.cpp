// mark_read (design 0068): timing marks after a cursor, for an agent or `sonde marks`.

#include <sonde/schema.h>
#include <sonde/server.h>

#include "marks_p.h"
#include "server_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>

#include <algorithm>
#include <limits>

namespace Sonde::Detail {
namespace {

constexpr int kDefaultLimit = 2000; ///< Marks a call reads, unless it says.
constexpr int kMaxLimit = 10000; ///< Marks a call may read.

/// @brief The mark_read tool.
ToolResult markRead(const QJsonObject &args)
{
    const qint64 after = std::max<qint64>(0, args.value(QStringLiteral("after")).toInteger());
    const int limit =
            std::clamp(args.value(QStringLiteral("limit")).toInt(kDefaultLimit), 1, kMaxLimit);
    QList<QRegularExpression> filters;
    for (const auto &name : args.value(QStringLiteral("names")).toArray()) {
        filters << QRegularExpression::fromWildcard(name.toString(), Qt::CaseSensitive,
                                                    QRegularExpression::NonPathWildcardConversion);
    }
    const auto wanted = [&](const std::string &name) {
        if (filters.isEmpty())
            return true;
        const QString n = QString::fromStdString(name);
        return std::any_of(filters.cbegin(), filters.cend(),
                           [&](const QRegularExpression &re) { return re.match(n).hasMatch(); });
    };

    const MarkBatch batch = readMarks(static_cast<std::uint64_t>(after) + 1);
    std::uint64_t next = batch.complete - 1;
    QJsonArray marks;
    std::int64_t base = 0;
    std::uint64_t read = 0; // marks read up to next, wanted or not
    for (const MarkRecord &m : batch.marks) {
        ++read;
        if (!wanted(m.name))
            continue;
        if (marks.isEmpty())
            base = m.ns;
        QJsonArray line{ static_cast<qint64>(m.ns - base), QString::fromStdString(m.name),
                         QString::fromStdString(m.id), QString::fromStdString(m.thread) };
        if (m.cut)
            line.append(QStringLiteral("cut"));
        marks.append(line);
        if (marks.size() == limit) {
            next = m.number;
            break;
        }
    }
    const std::uint64_t lost = next - static_cast<std::uint64_t>(after) - read;
    QJsonObject out{ { QStringLiteral("clock"), QString::fromStdString(markClock()) },
                     { QStringLiteral("baseNs"), QString::number(base) },
                     { QStringLiteral("next"), static_cast<qint64>(next) },
                     { QStringLiteral("marks"), marks } };
    if (lost > 0)
        out.insert(QStringLiteral("lost"), static_cast<qint64>(lost));
    QString message = QStringLiteral("%1 marks after %2; give \"after\": %3 for the next.")
                              .arg(marks.size())
                              .arg(after)
                              .arg(next);
    if (lost > 0) {
        message += QStringLiteral(" %1 were lost: overwritten before they were read "
                                  "(Sonde::setMarkCapacity).")
                           .arg(lost);
    }
    return ToolResult::structured(out).setMessage(message);
}

} // namespace

void installMarkRead(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("mark_read");
    def.title = QStringLiteral("Read timing marks");
    def.description = QStringLiteral("Timing marks (Sonde::mark). Across processes, run "
                                     "`sonde marks`.");
    def.inputSchema = Schema::object({
            { QStringLiteral("after"),
              Schema::property(JsonType::Integer, QStringLiteral("A reply's next.")) },
            { QStringLiteral("names"),
              Schema::arrayProperty(Schema::property(JsonType::String, { }),
                                    QStringLiteral("* matches any text.")) },
            { QStringLiteral("limit"),
              Schema::property(JsonType::Integer, QStringLiteral("Max 10000.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    // At the first mark, which may be on any thread: the tool is added on the server's.
    whenMarked([server = QPointer<Server>(&server), def] {
        QMetaObject::invokeMethod(
                server,
                [server, def] {
                    if (!server || server->hasTool(def.name))
                        return;
                    // It reads only the marks, so it answers while the main thread is blocked.
                    ServerPrivate::get(server)->addThreadSafeTool(def, [](const ToolCall &call) {
                        call.finish(markRead(call.arguments()));
                    });
                },
                Qt::QueuedConnection);
    });
}

} // namespace Sonde::Detail
