/// @file resources.cpp
/// @brief `sonde resources` and `sonde read URI` (design 0112).

#include "resources.h"

#include "arguments.h"
#include "commands.h"
#include "common.h"
#include "describe.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMimeDatabase>
#include <QtCore/QSet>
#include <QtCore/QTime>

#include <optional>
#include <utility>

namespace Sonde::Cli {

namespace {

/// @brief Pages a list may have before sonde stops asking: a bound against a server whose
///        cursor never ends.
constexpr int kMaxPages = 1000;

/// @brief Every entry of list method @p method (`resources/list`, say), under @p key in each
///        page, following `nextCursor` until there is none.
QJsonArray listAll(Client &client, const QString &method, const QString &key)
{
    QJsonArray all;
    QSet<QString> seen;
    QString cursor;
    for (int page = 0; page < kMaxPages; ++page) {
        QJsonObject params;
        if (!cursor.isEmpty())
            params.insert(QStringLiteral("cursor"), cursor);
        const QJsonObject result = client.request(method, params);
        for (const auto &entry : result.value(key).toArray())
            all.append(entry);
        cursor = result.value(QStringLiteral("nextCursor")).toString();
        if (cursor.isEmpty() || seen.contains(cursor))
            break;
        seen.insert(cursor);
    }
    return all;
}

/// @brief What a list entry is called, after its URI: its title, its name if that isn't its
///        URI, or the first sentence of its description.
QString labelOf(const QJsonObject &entry, const QString &uri)
{
    QString title = entry.value(QStringLiteral("title")).toString();
    if (!title.isEmpty())
        return title;
    QString name = entry.value(QStringLiteral("name")).toString();
    if (!name.isEmpty() && name != uri)
        return name;
    return firstSentence(entry.value(QStringLiteral("description")).toString());
}

/// @brief The widest a URI column grows: a longer URI pushes its own line's columns right.
constexpr qsizetype kMaxUriColumn = 48;

/// @brief The width of the URI column: the longest URI or template under @p key in @p lists,
///        up to kMaxUriColumn.
qsizetype uriColumn(const QList<std::pair<QJsonArray, QString>> &lists)
{
    qsizetype width = 0;
    for (const auto &[entries, key] : lists) {
        for (const auto &e : entries)
            width = qMax(width, e.toObject().value(key).toString().size());
    }
    return qMin(width, kMaxUriColumn);
}

/// @brief One line of `sonde resources` for @p entry, whose URI or template is under @p key,
///        its label starting at column @p column plus one.
QString lineFor(const QJsonObject &entry, const QString &key, qsizetype column)
{
    const QString uri = entry.value(key).toString();
    const QString label = labelOf(entry, uri);
    const QString mimeType = entry.value(QStringLiteral("mimeType")).toString();
    QString line = uri.leftJustified(column) + u' ' + label;
    if (!mimeType.isEmpty())
        line = line.leftJustified(column + 30) + u' ' + mimeType;
    return line.trimmed();
}

/// @brief `sonde resources [--json]`.
void listResources(Client &client, bool json)
{
    const QJsonArray resources =
            listAll(client, QStringLiteral("resources/list"), QStringLiteral("resources"));
    const QJsonArray templates = listAll(client, QStringLiteral("resources/templates/list"),
                                         QStringLiteral("resourceTemplates"));
    if (json) {
        print(QString::fromUtf8(
                QJsonDocument(QJsonObject{ { QStringLiteral("resources"), resources },
                                           { QStringLiteral("resourceTemplates"), templates } })
                        .toJson(QJsonDocument::Compact)));
        return;
    }
    if (resources.isEmpty() && templates.isEmpty()) {
        print(QStringLiteral("The application lists no resources."));
        return;
    }
    const qsizetype column = uriColumn(
            { { resources, QStringLiteral("uri") }, { templates, QStringLiteral("uriTemplate") } });
    for (const auto &r : resources)
        print(lineFor(r.toObject(), QStringLiteral("uri"), column));
    if (!templates.isEmpty()) {
        if (!resources.isEmpty())
            print(QString());
        print(QStringLiteral("Templates:"));
        for (const auto &t : templates)
            print(lineFor(t.toObject(), QStringLiteral("uriTemplate"), column));
    }
    print(QStringLiteral("\n`sonde read URI` prints one; for a template, its URI with the "
                         "variables filled in."));
}

} // namespace

QString extensionFor(const QString &mimeType)
{
    if (mimeType.isEmpty())
        return QStringLiteral("bin");
    const QMimeType type = QMimeDatabase().mimeTypeForName(mimeType);
    const QString suffix = type.isValid() ? type.preferredSuffix() : QString();
    return suffix.isEmpty() ? QStringLiteral("bin") : suffix;
}

ResourceOutput saveResourceContents(const QJsonObject &result, const QString &file,
                                    const std::function<QString()> &dir)
{
    std::optional<QString> directory;
    ResourceOutput out;
    const QJsonArray contents = result.value(QStringLiteral("contents")).toArray();
    for (const auto &v : contents) {
        const QJsonObject item = v.toObject();
        const QString mimeType = item.value(QStringLiteral("mimeType")).toString();
        if (contents.size() > 1) {
            const QString uri = item.value(QStringLiteral("uri")).toString();
            out.lines << (mimeType.isEmpty() ? QStringLiteral("[%1]").arg(uri)
                                             : QStringLiteral("[%1, %2]").arg(uri, mimeType));
        }
        if (!item.contains(QStringLiteral("blob"))) {
            QString text = item.value(QStringLiteral("text")).toString();
            if (text.endsWith(u'\n'))
                text.chop(1); // print() ends the line
            out.lines << text;
            continue;
        }
        QString path = file;
        if (file.isEmpty() || !out.files.isEmpty()) {
            if (!directory)
                directory = dir();
            path = freeImagePath(*directory, extensionFor(mimeType));
        }
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            fail(QStringLiteral("cannot write %1: %2").arg(path, f.errorString()), 1);
        f.write(QByteArray::fromBase64(item.value(QStringLiteral("blob")).toString().toLatin1()));
        out.files << shownPath(path);
        out.lines << QStringLiteral("[%1 saved to %2 at %3]")
                             .arg(mimeType.isEmpty() ? QStringLiteral("contents") : mimeType,
                                  shownPath(path),
                                  QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz")));
    }
    return out;
}

QStringList resourceUris(Client &client)
{
    QStringList uris;
    for (const auto &r :
         listAll(client, QStringLiteral("resources/list"), QStringLiteral("resources"))) {
        uris << r.toObject().value(QStringLiteral("uri")).toString();
    }
    return uris;
}

void resourcesCommand(const Options &options, const QString &command, const QStringList &rest)
{
    // The options may come after the command too (design 0067).
    Options merged = options;
    QStringList words = rest;
    takeOptionsAnywhere(words, merged);
    const Arguments arguments = parseArguments(Sonde::Cli::command(command)->spec, words);
    const bool json = arguments.flags.contains(QStringLiteral("--json"));
    Client client = clientFrom(merged);
    if (command == QLatin1StringView("resources")) {
        if (!arguments.positionals.isEmpty())
            fail(QStringLiteral("usage: sonde resources [--json]; sonde read URI reads one"));
        listResources(client, json);
        return;
    }
    if (arguments.positionals.size() != 1)
        fail(QStringLiteral("usage: sonde read URI [--json] (sonde resources lists them)"));
    const QJsonObject result =
            client.request(QStringLiteral("resources/read"),
                           { { QStringLiteral("uri"), arguments.positionals.first() } });
    if (json) {
        print(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)));
        return;
    }
    const ResourceOutput output =
            saveResourceContents(result, merged.image, [&] { return imageDirectory(merged); });
    for (const QString &line : output.lines)
        print(line);
}

} // namespace Sonde::Cli
