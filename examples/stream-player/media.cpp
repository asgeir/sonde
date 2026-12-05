/// @file media.cpp
/// @brief The packet format, thread names and logging categories.

#include "media.h"

#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#  include <pthread.h>
#endif

Q_LOGGING_CATEGORY(lcNet, "player.net")
Q_LOGGING_CATEGORY(lcDecode, "player.decode")
Q_LOGGING_CATEGORY(lcAudio, "player.audio")
Q_LOGGING_CATEGORY(lcVideo, "player.video")
Q_LOGGING_CATEGORY(lcSupervisor, "player.supervisor")

namespace Player {

namespace {

/// @brief The sum of @p bytes' bytes, modulo 256.
quint8 checksum(const QByteArray &bytes)
{
    quint8 sum = 0;
    for (const char c : bytes)
        sum = static_cast<quint8>(sum + static_cast<quint8>(c));
    return sum;
}

/// @brief @p bytes, each byte xor @p key.
QByteArray xored(QByteArray bytes, quint8 key)
{
    for (char &c : bytes)
        c = static_cast<char>(static_cast<quint8>(c) ^ key);
    return bytes;
}

} // namespace

QByteArray packetize(const QByteArray &body, quint8 key)
{
    QByteArray payload = xored(body, key);
    payload.prepend(static_cast<char>(checksum(body)));
    return payload;
}

std::optional<QByteArray> depacketize(const QByteArray &payload, quint8 key)
{
    if (payload.isEmpty())
        return std::nullopt;
    QByteArray body = xored(payload.mid(1), key);
    if (checksum(body) != static_cast<quint8>(payload.at(0)))
        return std::nullopt;
    return body;
}

QByteArray encode(const AudioBody &body)
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << body.firstSample << body.count << body.frequency << body.rate;
    return bytes;
}

QByteArray encode(const VideoBody &body)
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << body.frame << body.inputs << body.interlaced;
    return bytes;
}

AudioBody decodeAudioBody(const QByteArray &bytes)
{
    AudioBody body;
    QDataStream in(bytes);
    in >> body.firstSample >> body.count >> body.frequency >> body.rate;
    return body;
}

VideoBody decodeVideoBody(const QByteArray &bytes)
{
    VideoBody body;
    QDataStream in(bytes);
    in >> body.frame >> body.inputs >> body.interlaced;
    return body;
}

void nameThisThread(const QString &name)
{
    // The system limits names: 15 bytes on Linux, 63 on macOS.
#if defined(Q_OS_LINUX)
    pthread_setname_np(pthread_self(), name.left(15).toUtf8().constData());
#elif defined(Q_OS_MACOS)
    pthread_setname_np(name.left(63).toUtf8().constData());
#else
    Q_UNUSED(name);
#endif
}

void registerTypes()
{
    qRegisterMetaType<Player::Media>();
}

} // namespace Player
