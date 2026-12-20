/// @file common.cpp
/// @brief Stopping, printing, and JSON values written as the Python `sonde` wrote them.

#include "common.h"

#include "localname_p.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Sonde::Cli {

namespace {

/// @brief Writes @p text to @p stream in UTF-8.
void writeTo(FILE *stream, const QString &text)
{
    const QByteArray bytes = text.toUtf8();
    static_cast<void>(std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stream));
}

/// @brief A JSON number as Python shows it: an integer without a fraction, otherwise its
///        shortest representation.
QString pyNumber(double d)
{
    constexpr double kExact = 9007199254740992.0; // 2^53: every integer below is exact
    if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < kExact)
        return QString::number(static_cast<qint64>(d));
    return QString::number(d, 'g', QLocale::FloatingPointShortest);
}

/// @brief @p text as Python's repr() quotes it.
QString pyQuote(const QString &text)
{
    const QChar quote = text.contains(u'\'') && !text.contains(u'"') ? u'"' : u'\'';
    QString out = quote;
    for (const QChar c : text) {
        if (c == u'\\' || c == quote) {
            out += u'\\';
            out += c;
        } else if (c == u'\n') {
            out += QStringLiteral("\\n");
        } else if (c == u'\r') {
            out += QStringLiteral("\\r");
        } else if (c == u'\t') {
            out += QStringLiteral("\\t");
        } else if (c.unicode() < 0x20 || c.unicode() == 0x7f) {
            out += QStringLiteral("\\x%1").arg(uint{ c.unicode() }, 2, 16, QLatin1Char('0'));
        } else {
            out += c;
        }
    }
    return out + quote;
}

/// @brief @p text as a JSON string with only ASCII in it, as json.dumps() writes it.
QString jsonQuote(const QString &text)
{
    QString out = QStringLiteral("\"");
    for (const QChar c : text) {
        switch (c.unicode()) {
        case u'"':
            out += QStringLiteral("\\\"");
            break;
        case u'\\':
            out += QStringLiteral("\\\\");
            break;
        case u'\n':
            out += QStringLiteral("\\n");
            break;
        case u'\r':
            out += QStringLiteral("\\r");
            break;
        case u'\t':
            out += QStringLiteral("\\t");
            break;
        case u'\b':
            out += QStringLiteral("\\b");
            break;
        case u'\f':
            out += QStringLiteral("\\f");
            break;
        default:
            if (c.unicode() < 0x20 || c.unicode() > 0x7e) {
                out += QStringLiteral("\\u%1").arg(uint{ c.unicode() }, 4, 16, QLatin1Char('0'));
            } else {
                out += c;
            }
        }
    }
    return out + u'"';
}

} // namespace

void fail(const QString &message, int status)
{
    throw Exit(message, status);
}

void exitWith(int status)
{
    throw Exit(QString(), status);
}

void write(const QString &text)
{
    writeTo(stdout, text);
}

void print(const QString &text)
{
    writeTo(stdout, text + u'\n');
}

void printError(const QString &text)
{
    static_cast<void>(std::fflush(stdout));
    writeTo(stderr, text + u'\n');
    static_cast<void>(std::fflush(stderr));
}

QString localSocketHint()
{
    constexpr qsizetype kMaxNamed = 5;
    const QList<LocalName::Listener> found = LocalName::listeners();
    if (found.isEmpty())
        return { };
    QStringList lines{ QStringLiteral("A local socket here may be the application's:") };
    qsizetype width = 0;
    for (qsizetype i = 0; i < std::min(found.size(), kMaxNamed); ++i)
        width = std::max(width, found.at(i).name.size());
    for (qsizetype i = 0; i < std::min(found.size(), kMaxNamed); ++i) {
        const LocalName::Listener &l = found.at(i);
        lines << QStringLiteral("  %1   %2")
                         .arg(l.name.leftJustified(width), LocalName::describe(l.pid));
    }
    if (found.size() > kMaxNamed)
        lines << QStringLiteral("  and %1 more").arg(found.size() - kMaxNamed);
    const QString &first = found.first().name;
    lines << QStringLiteral("Use --local %1, or set SONDE_LOCAL=%1.").arg(first);
    return lines.join(u'\n');
}

QString nativePath(const QString &path)
{
    return QDir::toNativeSeparators(path);
}

void removeDirectory(const QString &path)
{
    const QFileInfo info(path);
    if (info.isSymLink() || info.isJunction()) {
        if (!QFile::remove(path))
            QDir().rmdir(path); // a junction, or a link to a directory on Windows
        return;
    }
    if (info.isDir())
        QDir(path).removeRecursively();
}

QString pyStr(const QJsonValue &value)
{
    return value.isString() ? value.toString() : pyRepr(value);
}

QString pyRepr(const QJsonValue &value)
{
    switch (value.type()) {
    case QJsonValue::Bool:
        return value.toBool() ? QStringLiteral("True") : QStringLiteral("False");
    case QJsonValue::Double:
        return pyNumber(value.toDouble());
    case QJsonValue::String:
        return pyQuote(value.toString());
    case QJsonValue::Array: {
        QStringList items;
        for (const auto &v : value.toArray())
            items.append(pyRepr(v));
        return u'[' + items.join(QStringLiteral(", ")) + u']';
    }
    case QJsonValue::Object: {
        QStringList items;
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            items.append(pyQuote(it.key()) + QStringLiteral(": ") + pyRepr(it.value()));
        return u'{' + items.join(QStringLiteral(", ")) + u'}';
    }
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        break;
    }
    return QStringLiteral("None");
}

QString pyJson(const QJsonValue &value)
{
    switch (value.type()) {
    case QJsonValue::Bool:
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    case QJsonValue::Double:
        return pyNumber(value.toDouble());
    case QJsonValue::String:
        return jsonQuote(value.toString());
    case QJsonValue::Array: {
        QStringList items;
        for (const auto &v : value.toArray())
            items.append(pyJson(v));
        return u'[' + items.join(QStringLiteral(", ")) + u']';
    }
    case QJsonValue::Object: {
        QStringList items;
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            items.append(jsonQuote(it.key()) + QStringLiteral(": ") + pyJson(it.value()));
        return u'{' + items.join(QStringLiteral(", ")) + u'}';
    }
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        break;
    }
    return QStringLiteral("null");
}

std::optional<QJsonValue> parseJson(const QByteArray &data, QString *error)
{
    // QJsonDocument reads only objects and arrays: read the value as an array's element.
    QJsonParseError parseError{ };
    const QJsonDocument doc = QJsonDocument::fromJson('[' + data + ']', &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        *error = QStringLiteral("%1 at character %2")
                         .arg(parseError.errorString())
                         .arg(qMax(0, parseError.offset - 1));
        return std::nullopt;
    }
    const QJsonArray array = doc.array();
    if (array.size() != 1) {
        *error = array.isEmpty() ? QStringLiteral("no value") : QStringLiteral("extra data");
        return std::nullopt;
    }
    return array.first();
}

} // namespace Sonde::Cli
