/// @file migrate.cpp
/// @brief `sonde migrate`: moving a project's files from the names before 0.5 (design 0028).

#include "migrate.h"

#include "common.h"
#include "instance_p.h"
#include "project.h"
#include "trust_p.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QProcess>
#include <QtCore/QStandardPaths>

#include <array>
#include <utility>

namespace Sonde::Cli {

namespace {

/// @brief The configuration file before 0.5.
constexpr QLatin1StringView kOldConfig{ ".qtmcp-run.json" };
/// @brief This machine's configuration file before 0.5.
constexpr QLatin1StringView kOldLocalConfig{ ".qtmcp-run.local.json" };
/// @brief The state directory before 0.5.
constexpr QLatin1StringView kOldState{ ".qtmcp-run" };

/// @brief The project's root: the directory of @p explicitConfig, or else the first one here
///        or above with a file from before 0.5 or a `.sonde`. Fails if there is none.
QString findRoot(const QString &explicitConfig)
{
    if (!explicitConfig.isEmpty())
        return QFileInfo(QDir::cleanPath(QDir::current().absoluteFilePath(explicitConfig))).path();
    QDir here = QDir::current();
    while (true) {
        for (const QString &mark :
             { QString(kOldConfig), QStringLiteral(".qtmcp"), QString(kProjectDir) }) {
            if (QFileInfo::exists(here.filePath(mark)))
                return here.absolutePath();
        }
        if (!here.cdUp()) {
            fail(QStringLiteral("no .qtmcp-run.json, .qtmcp or .sonde here or above: nothing to "
                                "migrate"));
        }
    }
}

/// @brief Whether git tracks @p path in the repository at @p root.
bool tracked(const QString &root, const QString &path)
{
    QProcess git;
    git.setWorkingDirectory(root);
    git.start(QStringLiteral("git"),
              { QStringLiteral("ls-files"), QStringLiteral("--error-unmatch"), path });
    return git.waitForFinished(-1) && git.exitStatus() == QProcess::NormalExit
            && git.exitCode() == 0;
}

/// @brief Moves @p from to @p to under @p root, with `git mv` if git tracks it, and says
///        how.
void move(const QString &root, const QString &from, const QString &to)
{
    // As the Python sonde: git gets, and the output shows, the platform's separators.
    const QString old = nativePath(from);
    const QString target = nativePath(to);
    QString how = QStringLiteral("moved");
    if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty() && tracked(root, old)) {
        QProcess git;
        git.setWorkingDirectory(root);
        git.setProcessChannelMode(QProcess::ForwardedChannels);
        git.start(QStringLiteral("git"), { QStringLiteral("mv"), old, target });
        if (!git.waitForFinished(-1) || git.exitStatus() != QProcess::NormalExit
            || git.exitCode() != 0) {
            fail(QStringLiteral("git mv %1 %2 failed").arg(old, target), 1);
        }
        how = QStringLiteral("git mv");
    } else if (!QDir(root).rename(from, to)) {
        fail(QStringLiteral("cannot move %1 to %2").arg(old, target), 1);
    }
    print(QStringLiteral("%1 %2 -> %3").arg(how, old, target));
}

/// @brief Every file in @p library, by its canonical path, with its path relative to it.
QHash<QString, QString> filesOf(const QString &library)
{
    QHash<QString, QString> files;
    QDirIterator it(library, QDir::Files | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        files.insert(Trust::canonicalOrClean(path), QDir(library).relativeFilePath(path));
    }
    return files;
}

/// @brief Points the trust grants of the files of the old library, @p before, at the files
///        in @p library, which they moved to (design 0023).
void moveGrants(const QHash<QString, QString> &before, const QString &library)
{
    const QString file = Trust::locate({ }).trustFile;
    QHash<QString, QString> moved;
    for (auto it = before.begin(); it != before.end(); ++it)
        moved.insert(it.key(), Trust::canonicalOrClean(library + u'/' + it.value()));
    QString error;
    const int changed = Trust::TrustStore(file).repath(moved, &error);
    if (changed < 0)
        fail(error);
    if (changed > 0) {
        print(QStringLiteral("updated %1 trust grant(s) in %2 for the moved QML files")
                      .arg(changed)
                      .arg(nativePath(file)));
    }
}

} // namespace

void migrate(const QString &explicitConfig)
{
    const QString root = findRoot(explicitConfig);
    const QDir dir(root);
    const std::array<std::pair<QString, QString>, 3> moves{ {
            { kOldConfig, QStringLiteral(".sonde/config.json") },
            { kOldLocalConfig, QStringLiteral(".sonde/local.json") },
            { QStringLiteral(".qtmcp/qml"), QStringLiteral(".sonde/qml") },
    } };
    QList<std::pair<QString, QString>> todo;
    QStringList clashes;
    for (const auto &[old, target] : moves) {
        if (!QFileInfo::exists(dir.filePath(old)))
            continue;
        todo.append({ old, target });
        if (QFileInfo::exists(dir.filePath(target)))
            clashes.append(nativePath(target));
    }
    if (!clashes.isEmpty()) {
        fail(QStringLiteral("both the old and the new files exist (%1): move them by hand")
                     .arg(clashes.join(QStringLiteral(", "))));
    }
    if (todo.isEmpty() && !QFileInfo::exists(dir.filePath(kOldState))) {
        print(QStringLiteral("nothing to migrate in %1").arg(nativePath(root)));
        return;
    }

    const QString oldLibrary = dir.filePath(QStringLiteral(".qtmcp/qml"));
    const QHash<QString, QString> libraryBefore =
            QFileInfo(oldLibrary).isDir() ? filesOf(oldLibrary) : QHash<QString, QString>();
    dir.mkpath(kProjectDir);
    for (const auto &[old, target] : std::as_const(todo))
        move(root, old, target);
    if (const QDir old(dir.filePath(QStringLiteral(".qtmcp"))); old.exists()
        && old.isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        dir.rmdir(QStringLiteral(".qtmcp"));
    }
    if (QFileInfo(dir.filePath(kOldState)).isDir()) {
        removeDirectory(dir.filePath(kOldState));
        print(QStringLiteral("removed .qtmcp-run/ (logs and state; sonde writes new ones in "
                             ".sonde/state/)"));
    }
    Project{ root }.makeState();
    print(QStringLiteral("wrote .sonde/.gitignore (local.json, state/)"));

    // Trust grants record each file's path: point them at the moved files (design 0023).
    if (!libraryBefore.isEmpty())
        moveGrants(libraryBefore, dir.filePath(QStringLiteral(".sonde/qml")));
    const QString ignore = dir.filePath(QStringLiteral(".gitignore"));
    if (QFile f(ignore); QFileInfo(ignore).isFile() && f.open(QIODevice::ReadOnly)
        && f.readAll().contains(QByteArray(kOldState.data(), kOldState.size()))) {
        print(QStringLiteral("note: %1 still lists .qtmcp-run/, which can go")
                      .arg(nativePath(ignore)));
    }
}

} // namespace Sonde::Cli
