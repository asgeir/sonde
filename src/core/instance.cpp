/// @file instance.cpp
/// @brief The instance key and the `{instance}` placeholder (design 0018).

#include "instance_p.h"
#include "sonde_wordlist_p.h"

#include <sonde/instance.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtNetwork/QTcpServer>

#include <cstring>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>

#  include <vector>
#endif

namespace Sonde {

namespace Instance {

#ifdef Q_OS_WIN
namespace {

/// @brief The path Windows reports for the file at @p path, as Python's os.path.realpath
///        gives it: without the `\\?\` prefix, and with '/' separators. Empty on failure.
QString finalPathName(const QString &path)
{
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    HANDLE file =
            CreateFileW(native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return { };
    std::vector<wchar_t> buffer(MAX_PATH);
    DWORD length = GetFinalPathNameByHandleW(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                                             FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length >= buffer.size()) {
        buffer.resize(length + 1);
        length = GetFinalPathNameByHandleW(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                                           FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    }
    CloseHandle(file);
    if (length == 0 || length >= buffer.size())
        return { };
    QString result = QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(length));
    if (result.startsWith(QLatin1StringView("\\\\?\\UNC\\")))
        result = QLatin1StringView("\\\\") + result.mid(8);
    else if (result.startsWith(QLatin1StringView("\\\\?\\")))
        result = result.mid(4);
    return QDir::fromNativeSeparators(result);
}

} // namespace
#endif

QString canonicalPath(const QString &path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
#ifdef Q_OS_WIN
    if (!canonical.isEmpty()) {
        if (const QString final = finalPathName(canonical); !final.isEmpty())
            return final;
    }
#endif
    return canonical;
}

QString executablePath()
{
    return canonicalPath(QCoreApplication::applicationFilePath());
}

quint64 keyBits(const QString &path)
{
    const QByteArray d = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1);
    quint64 v = 0;
    for (int i = 0; i < 5; ++i)
        v = (v << 8U) | quint64{ static_cast<quint8>(d.at(i)) };
    return v >> 7U; // the first 33 of those 40 bits
}

QString expandLocal(const QString &value)
{
    QString out = value;
    return out.replace(QStringLiteral("{instance}"), instanceKey());
}

QString longestKey()
{
    const char *longest = kBip39English.front();
    for (const char *word : kBip39English) {
        if (std::strlen(word) > std::strlen(longest))
            longest = word;
    }
    const auto word = QLatin1StringView(longest);
    return QStringLiteral("%1-%1-%1").arg(word);
}

namespace {

/// @brief `{instance}` or `{instance:<low>-<high>}`.
const QRegularExpression &placeholder()
{
    static const QRegularExpression re(QStringLiteral(R"(\{instance(?::(\d+)-(\d+))?\})"));
    return re;
}

} // namespace

std::optional<PortRange> portRange(const QString &value, QString *error)
{
    return portRange(value, executablePath(), error);
}

std::optional<PortRange> portRange(const QString &value, const QString &executable, QString *error)
{
    error->clear();
    const QRegularExpressionMatch m = placeholder().match(value);
    if (!m.hasMatch())
        return std::nullopt;
    uint low = kDefaultPortLow;
    uint high = kDefaultPortHigh;
    if (m.hasCaptured(1)) {
        low = m.captured(1).toUInt();
        high = m.captured(2).toUInt();
        if (low == 0 || high > 65535 || low > high) {
            *error = QStringLiteral("invalid port range in %1").arg(m.captured(0));
            return std::nullopt;
        }
    }
    const quint64 first = low + keyBits(executable) % (quint64{ high } - low + 1);
    return PortRange{ static_cast<quint16>(low), static_cast<quint16>(high),
                      static_cast<quint16>(first) };
}

quint16 freePort(const QHostAddress &host, const PortRange &range)
{
    const uint size = uint{ range.high } - range.low + 1;
    for (uint i = 0; i < size; ++i) {
        const auto port = static_cast<quint16>(range.low + (range.first - range.low + i) % size);
        QTcpServer probe;
        if (probe.listen(host, port))
            return port; // closed again when probe goes; listenHttp() takes it next
    }
    return 0;
}

std::optional<QString> expandHttp(const QString &value, QString *error)
{
    return expandHttp(value, executablePath(), error);
}

std::optional<QString> expandHttp(const QString &value, const QString &executable, QString *error)
{
    const auto range = portRange(value, executable, error);
    if (!range)
        return error->isEmpty() ? std::optional<QString>(value) : std::nullopt;
    QString out = value;
    return out.replace(placeholder(), QString::number(range->first));
}

} // namespace Instance

QString instanceKeyFor(const QString &path)
{
    const quint64 v = Instance::keyBits(path);
    constexpr quint64 kMask = 2047;
    return QStringLiteral("%1-%2-%3")
            .arg(QLatin1StringView(kBip39English.at((v >> 22U) & kMask)),
                 QLatin1StringView(kBip39English.at((v >> 11U) & kMask)),
                 QLatin1StringView(kBip39English.at(v & kMask)));
}

QString instanceKey()
{
    return instanceKeyFor(Instance::executablePath());
}

} // namespace Sonde
