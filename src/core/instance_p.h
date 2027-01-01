#pragma once

/// @file instance_p.h
/// @brief Private: the `{instance}` placeholder in SONDE_LOCAL and SONDE_HTTP (design 0018).

#include <sonde/sonde_core_export.h>

#include <QtCore/QString>
#include <QtNetwork/QHostAddress>

#include <optional>

namespace Sonde::Instance {

/// @brief The first port of the default `{instance}` range (design 0019: away from
///        common development ports, below the ephemeral and NodePort ranges).
constexpr quint16 kDefaultPortLow = 28600;
/// @brief The last port of the default `{instance}` range.
constexpr quint16 kDefaultPortHigh = 29599;

/// @brief The ports `{instance}` in a SONDE_HTTP value may use, and the first choice.
struct PortRange
{
    quint16 low = kDefaultPortLow; ///< First port of the range.
    quint16 high = kDefaultPortHigh; ///< Last port of the range.
    quint16 first = kDefaultPortLow; ///< The key's choice, tried first.
};

/// @brief @p path as sonde computes it too: absolute, with links resolved, or empty if
///        it doesn't exist. QFileInfo::canonicalFilePath(), and on Windows then the path
///        Windows reports for the file (GetFinalPathNameByHandleW, as Python's realpath
///        uses), which also expands 8.3 short names such as `RUNNER~1`. Used for the
///        instance key, app_info's executable and the paths trust grants store.
SONDE_CORE_EXPORT QString canonicalPath(const QString &path);

/// @brief canonicalPath() of the application's executable.
SONDE_CORE_EXPORT QString executablePath();

/// @brief The 33-bit number behind the instance key of @p path.
quint64 keyBits(const QString &path);

/// @brief @p value with `{instance}` replaced by the instance key.
QString expandLocal(const QString &value);

/// @brief A key as long as any instance key can be: the word list's longest word three
///        times (design 0191). A `"local"` name that fits with it fits in every checkout.
SONDE_CORE_EXPORT QString longestKey();

/// @brief The range of `{instance}` or `{instance:<low>-<high>}` in @p value.
/// @return The range, or std::nullopt: with @p error empty if there is no placeholder,
///         set if the range is invalid.
std::optional<PortRange> portRange(const QString &value, QString *error);

/// @brief portRange() for the executable at @p executable (canonical) instead of this one:
///        what the `sonde` command computes for the application it starts.
SONDE_CORE_EXPORT std::optional<PortRange> portRange(const QString &value,
                                                     const QString &executable, QString *error);

/// @brief The first port of @p range, from its first choice on and wrapping around, that
///        @p host can listen on right now, or 0 if none. Tested quietly, with a throwaway
///        QTcpServer, so taken ports print nothing (design 0019).
quint16 freePort(const QHostAddress &host, const PortRange &range);

/// @brief @p value with `{instance}` or `{instance:<low>-<high>}` replaced by the key's
///        first-choice port.
/// @return The expanded value, or std::nullopt with @p error set if the range is invalid.
std::optional<QString> expandHttp(const QString &value, QString *error);

/// @brief expandHttp() for the executable at @p executable (canonical) instead of this one.
SONDE_CORE_EXPORT std::optional<QString> expandHttp(const QString &value, const QString &executable,
                                                    QString *error);

} // namespace Sonde::Instance
