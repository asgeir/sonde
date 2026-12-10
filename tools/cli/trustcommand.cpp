/// @file trustcommand.cpp
/// @brief `sonde trust`: trusting the QML templates and components of a library (design 0023).

#include "trustcommand.h"

#include "commands.h"

#include "arguments.h"
#include "common.h"
#include "instance_p.h"
#include "trust_p.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

namespace Sonde::Cli {

namespace {

/// @brief The SHA-256 of the file at @p path, in hex; fails if it can't be read.
QString fileSha256(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        fail(QStringLiteral("cannot read %1: %2").arg(nativePath(path), f.errorString()), 1);
    return Trust::sha256(f.readAll());
}

/// @brief Whether the file @p name is part of a library: QML, JavaScript, or a qmldir.
bool isLibraryFile(const QString &name)
{
    return name.endsWith(QLatin1StringView(".qml")) || name.endsWith(QLatin1StringView(".js"))
            || name.endsWith(QLatin1StringView(".mjs")) || name == QLatin1StringView("qmldir");
}

/// @brief Every library file in @p directory and below: each directory's files by name, then
///        its subdirectories, as the Python `sonde` walked them. Links are left out: one
///        could loop, or reach a file outside the library.
QStringList allLibraryFiles(const QString &directory)
{
    const QDir dir(directory);
    QStringList found;
    for (const QString &name :
         dir.entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks, QDir::Name)) {
        if (isLibraryFile(name))
            found.append(directory + u'/' + name);
    }
    for (const QString &name : dir.entryList(
                 QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name))
        found += allLibraryFiles(directory + u'/' + name);
    return found;
}

/// @brief The files @p names refer to in @p library; fails if one isn't there.
QStringList libraryFiles(const QString &library, const QStringList &names)
{
    QStringList files;
    for (const QString &name : names) {
        const QString relative = libraryRelativePath(name);
        const QString path = library + u'/' + relative;
        if (!QFileInfo(path).isFile())
            fail(QStringLiteral("no %1 in %2").arg(relative, nativePath(library)));
        files.append(path);
    }
    return files;
}

/// @brief `sonde trust --list`: every grant in @p entries of the store in @p file, and
///        whether its file still matches.
void listTrusted(const QList<Trust::Entry> &entries, const QString &file)
{
    print(QStringLiteral("trust file: ") + nativePath(file));
    if (entries.isEmpty()) {
        print(QStringLiteral("nothing is trusted"));
        return;
    }
    for (const Trust::Entry &e : entries) {
        QString state;
        if (!QFileInfo(e.path).isFile()) {
            state = QStringLiteral("file gone");
        } else if (fileSha256(e.path) == e.sha256) {
            state = QStringLiteral("matches");
        } else {
            state = QStringLiteral("file changed since");
        }
        const QString where = e.where == QLatin1StringView("everywhere")
                ? e.where
                : QStringLiteral("in ") + e.where;
        print(QStringLiteral("%1: %2, trusted %3 (%4, %5), %6")
                      .arg(e.name, e.path, where, e.how, e.date, state));
    }
}

} // namespace

QString libraryRelativePath(const QString &name)
{
    if (name.contains(u'/'))
        return name;
    if (!name.isEmpty() && name.front().isUpper())
        return QStringLiteral("components/%1.qml").arg(name);
    return name + QStringLiteral(".qml");
}

QString libraryFileName(const QString &relative)
{
    if (!relative.contains(u'/') && relative.endsWith(QLatin1StringView(".qml")))
        return relative.chopped(4);
    return relative;
}

TrustRequest parseTrustArguments(const QStringList &args)
{
    const Arguments parsed = parseArguments(command(QStringLiteral("trust"))->spec, args);
    TrustRequest request;
    request.names = parsed.positionals;
    request.user = parsed.flags.contains(QStringLiteral("--user"));
    request.all = parsed.flags.contains(QStringLiteral("--all"));
    request.list = parsed.flags.contains(QStringLiteral("--list"));
    request.revoke = parsed.flags.contains(QStringLiteral("--revoke"));
    return request;
}

void trustCommand(const TrustRequest &request)
{
    // The project library is searched for from here only: sonde has no executable to start
    // from, as the application has.
    const Trust::Locations where = Trust::locate(
            { { QDir::currentPath(), QStringLiteral("above the working directory") } });
    const Trust::TrustStore store(where.trustFile);
    QString error;
    const auto entries = store.entries(&error);
    if (!entries)
        fail(error);
    if (request.list) {
        listTrusted(*entries, where.trustFile);
        return;
    }
    const QString library = request.user ? where.user : where.project;
    if (library.isEmpty()) {
        fail(QStringLiteral(
                "no project library: no .sonde or .git here or above; set SONDE_QML_LIBRARY"));
    }
    const QString which = request.user ? QStringLiteral("user") : QStringLiteral("project");
    if (request.revoke) {
        if (request.names.isEmpty())
            fail(QStringLiteral("name the files to revoke"));
        QStringList gone;
        for (const QString &path : libraryFiles(library, request.names))
            gone.append(Instance::canonicalPath(path));
        const int removed = store.revoke(gone, &error);
        if (removed < 0)
            fail(error);
        print(QStringLiteral("revoked %1 entr%2")
                      .arg(removed)
                      .arg(removed == 1 ? QStringLiteral("y") : QStringLiteral("ies")));
        return;
    }
    QStringList paths;
    if (request.all) {
        paths = allLibraryFiles(library);
        if (paths.isEmpty())
            fail(QStringLiteral("no QML files in %1").arg(nativePath(library)));
    } else if (!request.names.isEmpty()) {
        paths = libraryFiles(library, request.names);
    } else {
        fail(QStringLiteral("name the templates or components to trust, or use --all or --list"));
    }
    QList<Trust::TrustedFile> files;
    for (const QString &path : std::as_const(paths)) {
        const QString digest = fileSha256(path);
        const QString relative = QDir::cleanPath(QDir(library).relativeFilePath(path));
        files.append({ libraryFileName(relative), Instance::canonicalPath(path), digest });
        print(QStringLiteral("trusted %1 (%2 library, sha256 %3)")
                      .arg(nativePath(path), which, digest.left(12)));
        // What it imports from outside the libraries isn't covered (design 0092).
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            for (const QString &outside :
                 Trust::outsideImports(path, file.readAll(), { where.project, where.user })) {
                print(QStringLiteral("  it imports %1, outside the libraries: trust doesn't "
                                     "check what is there")
                              .arg(nativePath(outside)));
            }
        }
    }
    if (!store.trust(files, true, QString(), QStringLiteral("user"), &error))
        fail(error);
}

} // namespace Sonde::Cli
