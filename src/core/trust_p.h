#pragma once

/// @file trust_p.h
/// @brief Private: where the QML template libraries and the trust file are, and the trust
///        store (designs 0023 and 0030). In Core, not Quick, because the `sonde` command reads
///        and writes them too, and must agree with the application.

#include <QtCore/QHash>
#include <sonde/sonde_core_export.h>

#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>

namespace Sonde::Trust {

/// @brief The two libraries.
enum class Library {
    Project, ///< `.sonde/qml/` in the checkout.
    User, ///< `sonde/qml/` in the user's configuration directory.
};

/// @brief "project" or "user".
SONDE_CORE_EXPORT QString libraryName(Library library);

/// @brief Sonde's configuration directory: `$XDG_CONFIG_HOME/sonde` if that is set to an
///        absolute path (on every platform), otherwise `~/.config/sonde` (Linux and macOS
///        alike) or `%LOCALAPPDATA%/sonde` (Windows).
SONDE_CORE_EXPORT QString configDirectory();

/// @brief @p path made canonical if it exists, otherwise only absolute and clean.
SONDE_CORE_EXPORT QString canonicalOrClean(const QString &path);

/// @brief Where the libraries and the trust file are.
struct SONDE_CORE_EXPORT Locations
{
    QString project; ///< The project library's directory (may not exist yet), or empty.
    QString checkoutRoot; ///< The checkout's directory (canonical), or empty if none was found.
    QString projectFoundBy; ///< How the project library was found, for the reply.
    QString user; ///< The user library's directory (may not exist yet).
    QString trustFile; ///< The trust store's file (may not exist yet).

    /// @brief The directory of @p library (empty for a project library that wasn't found).
    QString directory(Library library) const
    {
        return library == Library::Project ? project : user;
    }
    /// @brief Where a grant for "this checkout" applies: the checkout, or else the executable.
    QString scopeKey() const;
};

/// @brief A directory to search upwards from for the project library, and how to say so.
struct Start
{
    QString directory; ///< Where the search starts.
    QString how; ///< For the reply, e.g. "above the working directory".
};

/// @brief Finds the libraries and the trust file now (the environment may change).
///
/// `SONDE_QML_LIBRARY` names the project library; otherwise it is the first `.sonde/qml/`
/// above any of @p starts, in order, else `.sonde/qml/` in the first checkout (a directory
/// with `.sonde` or `.git`) above them. `SONDE_TRUST_FILE` names the trust file.
SONDE_CORE_EXPORT Locations locate(const QList<Start> &starts);

/// @brief The file of template or component @p name in @p directory.
SONDE_CORE_EXPORT QString filePath(const QString &directory, const QString &name, bool component);

/// @brief The SHA-256 of @p data, in hex.
SONDE_CORE_EXPORT QString sha256(const QByteArray &data);

/// @brief The directories and files that @p data, the file @p path, imports by path
///        (`import "../shared"`), outside every directory of @p libraries (design 0092).
/// @details Trust covers the files of the libraries only: what is outside is loaded as it is
///          then, so the trust refusal and `sonde trust` name it. Module imports, and URLs
///          with a scheme, are left out.
SONDE_CORE_EXPORT QStringList outsideImports(const QString &path, const QByteArray &data,
                                             const QStringList &libraries);

/// @brief A file to trust: how it is named, where it is, and its content's hash.
struct TrustedFile
{
    QString name; ///< A template's name, or the file's path in its library.
    QString path; ///< The full path on disk.
    QString sha256; ///< The SHA-256 of its content, in hex.
};

/// @brief One grant in the trust store.
struct Entry
{
    QString sha256; ///< The trusted content's hash.
    QString where; ///< "everywhere", or the checkout (or executable) it applies to.
    QString how; ///< "user", "app" or "saved".
    QString date; ///< When, in UTC (ISO 8601).
    QString path; ///< The file's path when it was trusted.
    QString name; ///< Its name then.

    /// @brief Whether every field is the same.
    bool operator==(const Entry &other) const
    {
        return sha256 == other.sha256 && where == other.where && how == other.how
                && date == other.date && path == other.path && name == other.name;
    }
};

/// @brief The trust store: which file contents the user trusts, and where.
class SONDE_CORE_EXPORT TrustStore
{
public:
    /// @brief The store in @p file (read on every call: other processes write it too).
    explicit TrustStore(QString file) : m_file(std::move(file)) { }

    /// @brief Why a file at @p path with content @p hash isn't trusted for @p scopeKey,
    ///        or an empty string if it is.
    QString untrustedReason(const QString &path, const QString &hash,
                            const QString &scopeKey) const;

    /// @brief Records @p files as trusted, @p everywhere or for @p scopeKey only.
    /// @param how "user", "app" or "saved".
    /// @return Whether the store was written; otherwise @p error says why.
    bool trust(const QList<TrustedFile> &files, bool everywhere, const QString &scopeKey,
               const QString &how, QString *error) const;

    /// @brief Every grant (none if the file doesn't exist); nothing, with @p error set, if it
    ///        can't be read.
    std::optional<QList<Entry>> entries(QString *error) const;

    /// @brief Removes every grant recorded for a file at one of @p paths.
    /// @return How many were removed, or -1 with @p error set.
    int revoke(const QStringList &paths, QString *error) const;

    /// @brief Changes the path of every grant recorded for a file that moved: a key of
    ///        @p moved, to its value. Writes the store only if a grant changed.
    /// @return How many grants changed, or -1 with @p error set.
    int repath(const QHash<QString, QString> &moved, QString *error) const;

private:
    QString m_file; ///< The store's file.
};

} // namespace Sonde::Trust
