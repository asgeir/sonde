/// @file network.cpp
/// @brief The simulated network.

#include "network.h"

#include <algorithm>

namespace Player {

namespace {

constexpr int AudioRate = 44100; ///< The sender's samples per second.
constexpr int AudioPacketMs = 20; ///< Audio per packet.
constexpr int KeyFrameInterval = 60; ///< Frames from one key frame to the next.

} // namespace

NetworkSession::NetworkSession(const SessionContext &context, const SessionSettings &settings,
                               QObject *parent)
    : QObject(parent), m_context(context), m_settings(settings), m_random(settings.seed)
{
    setObjectName(QStringLiteral("networkSession%1").arg(context.id));
    const auto first = static_cast<quint16>(m_random.bounded(65536));
    m_audioSequence = settings.firstSequence.value_or(first);
    m_videoSequence = settings.firstSequence.value_or(static_cast<quint16>(first + 32768));
    m_audioTimer.setParent(this);
    m_videoTimer.setParent(this);
    m_audioTimer.setTimerType(Qt::PreciseTimer);
    m_videoTimer.setTimerType(Qt::PreciseTimer);
    m_audioTimer.setInterval(AudioPacketMs);
    m_videoTimer.setInterval(1000 / 30);
    connect(&m_audioTimer, &QTimer::timeout, this, &NetworkSession::sendAudio);
    connect(&m_videoTimer, &QTimer::timeout, this, &NetworkSession::sendVideo);
}

void NetworkSession::start()
{
    qCInfo(lcNet) << "session" << id() << "started";
    // Capture starts now, which may be a while after the session opened and its clock
    // started: the stages play each packet a playout delay after its capture.
    m_startUs = m_context.clock.now();
    m_audioTimer.start();
    m_videoTimer.start();
}

void NetworkSession::stop()
{
    if (m_stopped)
        return;
    m_stopped = true;
    m_audioTimer.stop();
    m_videoTimer.stop();
    qCInfo(lcNet) << "session" << id() << "stopped";
}

void NetworkSession::requestKeyFrame()
{
    ++m_keyRequests;
    m_keyRequested = true;
    qCInfo(lcNet) << "session" << id() << "key frame requested";
}

void NetworkSession::input(QPointF position)
{
    ++m_inputs;
    qCDebug(lcNet) << "session" << id() << "input at" << position;
}

void NetworkSession::sendAudio()
{
    // A packet is whole once its last sample is captured. A tick may find none, or, after a
    // stall of this thread, several: QTimer doesn't fire the ticks it missed.
    constexpr qint64 count = AudioRate * AudioPacketMs / 1000;
    const qint64 now = m_context.clock.now();
    while (!m_stopped && m_startUs + (m_samples + count) * 1000000 / AudioRate <= now)
        sendAudioPacket();
}

void NetworkSession::sendVideo()
{
    // A frame is sent a frame's time after its capture, as the first tick sends the first.
    const qint64 now = m_context.clock.now();
    while (!m_stopped && m_startUs + (static_cast<qint64>(m_frames) + 1) * 1000000 / 30 <= now)
        sendVideoFrame();
}

void NetworkSession::sendAudioPacket()
{
    constexpr int count = AudioRate * AudioPacketMs / 1000;
    AudioBody body;
    body.firstSample = m_samples;
    body.count = count;
    body.frequency = static_cast<quint16>(330 + 110 * m_context.id);
    body.rate = AudioRate;
    Media packet;
    packet.kind = Media::Kind::AudioPacket;
    packet.sequence = m_audioSequence++;
    // The capture time of the packet's first sample.
    packet.pts = m_startUs + m_samples * 1000000 / AudioRate;
    packet.payload = packetize(encode(body), m_context.key);
    m_samples += count;
    deliver(packet, m_lastAudioDelivery);
}

void NetworkSession::sendVideoFrame()
{
    const bool key = m_frames % KeyFrameInterval == 0 || m_keyRequested;
    m_keyRequested = false;
    VideoBody body;
    body.frame = m_frames;
    body.inputs = static_cast<quint32>(m_inputs.load());
    body.interlaced = m_settings.interlaced;
    Media packet;
    packet.kind = Media::Kind::VideoPacket;
    packet.sequence = m_videoSequence++;
    packet.pts = m_startUs + static_cast<qint64>(m_frames) * 1000000 / 30;
    packet.key = key;
    packet.payload = packetize(encode(body), m_context.key);
    ++m_frames;
    deliver(packet, m_lastVideoDelivery);
}

void NetworkSession::deliver(const Media &packet, qint64 &lastDelivery)
{
    ++m_sent;
    if (m_random.generateDouble() * 100.0 < m_settings.lossPercent) {
        ++m_lost;
        return;
    }
    const qint64 now = m_context.clock.now();
    const qint64 delay = m_settings.jitterMs > 0
            ? static_cast<qint64>(m_random.bounded(m_settings.jitterMs + 1)) * 1000
            : 0;
    // Reassembly keeps each stream in order: a packet never arrives before the one before it.
    lastDelivery = std::max(lastDelivery, now + delay);
    const int wait = static_cast<int>((lastDelivery - now) / 1000);
    const bool audio = packet.isAudio();
    QTimer::singleShot(wait, Qt::PreciseTimer, this, [this, packet, audio] {
        if (m_stopped)
            return;
        if (audio) {
            Q_EMIT audioPacket(packet);
        } else {
            Q_EMIT videoPacket(packet);
        }
    });
}

NetworkService::NetworkService()
{
    setObjectName(QStringLiteral("networkService"));
}

NetworkSession *NetworkService::open(const SessionContext &context, const SessionSettings &settings)
{
    return new NetworkSession(context, settings, this);
}

void NetworkService::close(NetworkSession *session)
{
    session->stop();
    delete session;
}

} // namespace Player
