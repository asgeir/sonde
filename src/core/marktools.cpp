// mark_read (design 0068): timing marks after a cursor, for an agent or `sonde marks`.

#include <sonde/schema.h>
#include <sonde/server.h>

#include "marks_p.h"
#include "server_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>

#include <algorithm>
#include <memory>
#include <mutex>
#include <limits>

namespace Sonde::Detail {
namespace {

constexpr int kDefaultLimit = 2000; ///< Marks a call reads, unless it says.
constexpr int kMaxLimit = 10000; ///< Marks a call may read.

/// @brief The mark_read tool.
ToolResult markRead(const QJsonObject &args)
{
    qint64 after = std::max<qint64>(0, args.value(QStringLiteral("after")).toInteger());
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

    MarkBatch batch = readMarks(static_cast<std::uint64_t>(after) + 1);
    // A cursor past the last mark is from another run of the process: read this run's
    // marks from its first.
    const bool restarted = static_cast<std::uint64_t>(after) > batch.last;
    if (restarted) {
        after = 0;
        batch = readMarks(1);
    }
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
    // Gone before they were read. From the start, the rings kept only the latest: those
    // were overwritten. After a cursor, the reader fell behind: those were lost (0166).
    const std::uint64_t gone = next - static_cast<std::uint64_t>(after) - read;
    const bool fromStart = after == 0;
    QJsonObject out{ { QStringLiteral("clock"), QString::fromStdString(markClock()) },
                     { QStringLiteral("baseNs"), QString::number(base) },
                     { QStringLiteral("next"), static_cast<qint64>(next) },
                     { QStringLiteral("marks"), marks } };
    if (gone > 0) {
        out.insert(fromStart ? QStringLiteral("overwritten") : QStringLiteral("lost"),
                   static_cast<qint64>(gone));
    }
    if (restarted)
        out.insert(QStringLiteral("restarted"), true);
    QString message = QStringLiteral("%1 marks after %2; give \"after\": %3 for the next.")
                              .arg(marks.size())
                              .arg(after)
                              .arg(next);
    if (restarted) {
        message += QStringLiteral(" \"after\" was past the last mark, so it came from an "
                                  "earlier run of the application: these are from the start "
                                  "of this one.");
    }
    if (gone > 0 && fromStart) {
        message += QStringLiteral(" The rings keep each thread's latest %1 marks; %2 older ones "
                                  "were overwritten.")
                           .arg(markCapacity())
                           .arg(gone);
    } else if (gone > 0) {
        message += QStringLiteral(" %1 were lost: overwritten before they were read. Read "
                                  "more often, or raise SONDE_MARK_CAPACITY.")
                           .arg(gone);
    }
    return ToolResult::structured(out).setMessage(message);
}

} // namespace

void installMarkRead(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("mark_read");
    def.profile = ToolProfile::Monitor;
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
    // At the first mark, which may be on any thread: the tool is added on the server's. The
    // server may be going meanwhile: posting holds the lock that its destroyed() takes, so
    // the post is either done before ~QObject drops its posted events, or not done at all.
    struct Target
    {
        std::mutex mutex; ///< Guards server.
        Server *server = nullptr; ///< Null once it is being destroyed.
    };
    const auto target = std::make_shared<Target>();
    target->server = &server;
    QObject::connect(&server, &QObject::destroyed, [target] {
        const std::scoped_lock lock(target->mutex);
        target->server = nullptr;
    });
    whenMarked([target, def] {
        const std::scoped_lock lock(target->mutex);
        if (target->server == nullptr)
            return;
        QMetaObject::invokeMethod(
                target->server,
                [server = QPointer<Server>(target->server), def] {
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
