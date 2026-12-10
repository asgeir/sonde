/// @file trust.cpp
/// @brief Where the QML template libraries and the trust file are, and the trust store
///        (designs 0023 and 0030).

#include "instance_p.h"
#include "trust_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

#include <algorithm>
#include <functional>

namespace Sonde::Trust {

namespace {

/// @brief The "where" of a grant that applies in every checkout.
constexpr QStringView kEverywhere = u"everywhere";

/// @brief The first directory from @p start upwards for which @p matches holds, or empty.
QString searchUp(const QString &start, const std::function<bool(const QDir &)> &matches)
{
    QDir dir(start);
    while (true) {
        if (matches(dir))
            return dir.absolutePath();
        if (!dir.cdUp())
            return { };
    }
}

/// @brief The entries of the trust store in @p file (none if it doesn't exist); nothing,
///        with @p error set, if it can't be read.
std::optional<QJsonArray> readStore(const QString &file, QString *error)
{
    QFile f(file);
    if (!f.exists())
        return QJsonArray();
    if (!f.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("cannot read %1: %2").arg(file, f.errorString());
        return std::nullopt;
    }
    QJsonParseError parseError{ };
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        *error = QStringLiteral("%1 is not a trust file Sonde wrote: %2")
                         .arg(file, parseError.errorString());
        return std::nullopt;
    }
    return doc.object().value(QStringLiteral("files")).toArray();
}

/// @brief Writes @p entries to the store in @p file, creating its directory.
/// @return Whether it was written; otherwise @p error says why.
bool writeStore(const QString &file, const QJsonArray &entries, QString *error)
{
    if (!QDir().mkpath(QFileInfo(file).absolutePath())) {
        *error = QStringLiteral("cannot create the directory of %1").arg(file);
        return false;
    }
    QSaveFile out(file);
    const QJsonObject store{ { QStringLiteral("version"), 1 },
                             { QStringLiteral("files"), entries } };
    if (!out.open(QIODevice::WriteOnly)
        || out.write(QJsonDocument(store).toJson(QJsonDocument::Indented)) < 0 || !out.commit()) {
        *error = QStringLiteral("cannot write %1: %2").arg(file, out.errorString());
        return false;
    }
    return true;
}

} // namespace

QString libraryName(Library library)
{
    return library == Library::Project ? QStringLiteral("project") : QStringLiteral("user");
}

QString configDirectory()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    QString base;
    if (QDir::isAbsolutePath(xdg)) {
        base = xdg;
    } else {
#ifdef Q_OS_WIN
        base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
#else
        base = QDir::homePath() + QStringLiteral("/.config");
#endif
    }
    return QDir::cleanPath(base + QStringLiteral("/sonde"));
}

QString canonicalOrClean(const QString &path)
{
    const QString canonical = Instance::canonicalPath(path);
    return canonical.isEmpty() ? QDir::cleanPath(QDir(path).absolutePath()) : canonical;
}

QString Locations::scopeKey() const
{
    return checkoutRoot.isEmpty() ? canonicalOrClean(QCoreApplication::applicationFilePath())
                                  : checkoutRoot;
}

Locations locate(const QList<Start> &starts)
{
    Locations where;
    const QString config = configDirectory();
    where.user = config + QStringLiteral("/qml");
    const QString trustFile = qEnvironmentVariable("SONDE_TRUST_FILE");
    where.trustFile = trustFile.isEmpty() ? config + QStringLiteral("/trust.json")
                                          : QDir::cleanPath(QDir(trustFile).absolutePath());

    const QString explicitLibrary = qEnvironmentVariable("SONDE_QML_LIBRARY");
    if (!explicitLibrary.isEmpty()) {
        where.project = canonicalOrClean(explicitLibrary);
        where.checkoutRoot = where.project;
        where.projectFoundBy = QStringLiteral("SONDE_QML_LIBRARY");
        return where;
    }

    // An existing library first, then the checkout's root, where a new library goes.
    const auto hasLibrary = [](const QDir &d) {
        return QFileInfo(d.filePath(QStringLiteral(".sonde/qml"))).isDir();
    };
    const auto isCheckout = [](const QDir &d) {
        return d.exists(QStringLiteral(".sonde")) || d.exists(QStringLiteral(".git"));
    };
    for (const auto &matches : { std::function<bool(const QDir &)>(hasLibrary),
                                 std::function<bool(const QDir &)>(isCheckout) }) {
        for (const Start &start : starts) {
            const QString root = searchUp(start.directory, matches);
            if (root.isEmpty())
                continue;
            where.checkoutRoot = canonicalOrClean(root);
            where.project = where.checkoutRoot + QStringLiteral("/.sonde/qml");
            where.projectFoundBy = start.how;
            return where;
        }
    }
    return where;
}

QString filePath(const QString &directory, const QString &name, bool component)
{
    return component ? QStringLiteral("%1/components/%2.qml").arg(directory, name)
                     : QStringLiteral("%1/%2.qml").arg(directory, name);
}

QString sha256(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

namespace {

/// @brief @p path with its longest existing part made canonical, so a file that doesn't
///        exist yet compares with canonical directories (/var and /private/var on macOS).
QString canonicalAsFarAsItExists(const QString &path)
{
    QString existing = QDir::cleanPath(path);
    QString rest;
    while (!existing.isEmpty() && !QFileInfo::exists(existing)) {
        const qsizetype slash = existing.lastIndexOf(u'/');
        if (slash <= 0)
            return QDir::cleanPath(path);
        rest = existing.mid(slash) + rest;
        existing.truncate(slash);
    }
    return canonicalOrClean(existing) + rest;
}

} // namespace

QStringList outsideImports(const QString &path, const QByteArray &data,
                           const QStringList &libraries)
{
    // A path import is a string: `import "dir"`, `import "file.js" as Name`.
    static const QRegularExpression importLine(QStringLiteral(R"re(^\s*import\s+"([^"]+)")re"),
                                               QRegularExpression::MultilineOption);
    static const QRegularExpression scheme(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]+:"));
    const QDir dir = QFileInfo(path).absoluteDir();
    QStringList inside;
    for (const QString &library : libraries) {
        if (!library.isEmpty())
            inside << canonicalOrClean(library);
    }
    QStringList out;
    auto it = importLine.globalMatch(QString::fromUtf8(data));
    while (it.hasNext()) {
        const QString target = it.next().captured(1);
        if (scheme.match(target).hasMatch())
            continue; // qrc:, a network URL: not a file of the checkout
        const QString resolved = canonicalAsFarAsItExists(dir.absoluteFilePath(target));
        const bool covered = std::any_of(inside.cbegin(), inside.cend(), [&](const QString &l) {
            return resolved == l || resolved.startsWith(l + u'/');
        });
        if (!covered && !out.contains(resolved))
            out << resolved;
    }
    return out;
}

// --- TrustStore -------------------------------------------------------------

QString TrustStore::untrustedReason(const QString &path, const QString &hash,
                                    const QString &scopeKey) const
{
    QString error;
    const std::optional<QJsonArray> entries = readStore(m_file, &error);
    if (!entries)
        return QStringLiteral("new (%1)").arg(error);
    bool elsewhere = false;
    bool changed = false;
    for (const auto &v : *entries) {
        const QJsonObject e = v.toObject();
        const QString where = e.value(QStringLiteral("where")).toString();
        if (e.value(QStringLiteral("sha256")).toString() == hash) {
            if (where == kEverywhere || where == scopeKey)
                return { };
            elsewhere = true;
        } else if (e.value(QStringLiteral("path")).toString() == path) {
            changed = true;
        }
    }
    if (elsewhere)
        return QStringLiteral("saved in another checkout");
    return changed ? QStringLiteral("changed since you trusted it") : QStringLiteral("new");
}

bool TrustStore::trust(const QList<TrustedFile> &files, bool everywhere, const QString &scopeKey,
                       const QString &how, QString *error) const
{
    std::optional<QJsonArray> entries = readStore(m_file, error);
    if (!entries)
        return false;
    const QString where = everywhere ? kEverywhere.toString() : scopeKey;
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    for (const TrustedFile &f : files) {
        const bool known = std::any_of(entries->begin(), entries->end(), [&](const QJsonValue &v) {
            const QJsonObject e = v.toObject();
            return e.value(QStringLiteral("sha256")).toString() == f.sha256
                    && e.value(QStringLiteral("where")).toString() == where;
        });
        if (known)
            continue;
        entries->append(QJsonObject{ { QStringLiteral("sha256"), f.sha256 },
                                     { QStringLiteral("where"), where },
                                     { QStringLiteral("how"), how },
                                     { QStringLiteral("date"), now },
                                     { QStringLiteral("path"), f.path },
                                     { QStringLiteral("name"), f.name } });
    }
    return writeStore(m_file, *entries, error);
}

std::optional<QList<Entry>> TrustStore::entries(QString *error) const
{
    const std::optional<QJsonArray> stored = readStore(m_file, error);
    if (!stored)
        return std::nullopt;
    QList<Entry> out;
    for (const auto &v : *stored) {
        const QJsonObject e = v.toObject();
        out.append({ e.value(QStringLiteral("sha256")).toString(),
                     e.value(QStringLiteral("where")).toString(),
                     e.value(QStringLiteral("how")).toString(),
                     e.value(QStringLiteral("date")).toString(),
                     e.value(QStringLiteral("path")).toString(),
                     e.value(QStringLiteral("name")).toString() });
    }
    return out;
}

int TrustStore::revoke(const QStringList &paths, QString *error) const
{
    std::optional<QJsonArray> stored = readStore(m_file, error);
    if (!stored)
        return -1;
    QJsonArray kept;
    for (const auto &v : std::as_const(*stored)) {
        if (!paths.contains(v.toObject().value(QStringLiteral("path")).toString()))
            kept.append(v);
    }
    const int removed = static_cast<int>(stored->size() - kept.size());
    if (!writeStore(m_file, kept, error))
        return -1;
    return removed;
}

int TrustStore::repath(const QHash<QString, QString> &moved, QString *error) const
{
    std::optional<QJsonArray> stored = readStore(m_file, error);
    if (!stored)
        return -1;
    int changed = 0;
    for (auto &&v : *stored) {
        QJsonObject e = v.toObject();
        const auto to = moved.constFind(e.value(QStringLiteral("path")).toString());
        if (to == moved.constEnd())
            continue;
        e.insert(QStringLiteral("path"), *to);
        v = e;
        ++changed;
    }
    if (changed > 0 && !writeStore(m_file, *stored, error))
        return -1;
    return changed;
}

} // namespace Sonde::Trust
