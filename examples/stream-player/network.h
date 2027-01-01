#pragma once

/// @file network.h
/// @brief The simulated network: a service on its own thread, and the sessions it opens
///        (design 0057).

#include "media.h"

#include <QtCore/QObject>
#include <QtCore/QPointF>
#include <QtCore/QRandomGenerator>
#include <QtCore/QTimer>

#include <atomic>
#include <optional>

namespace Player {

/// @brief How a session's sender behaves.
struct SessionSettings
{
    quint32 seed = 1; ///< Seeds the session's loss, jitter and first sequence numbers.
    int jitterMs = 10; ///< Each packet is delayed by up to this much.
    double lossPercent = 0.5; ///< The share of packets lost.
    bool interlaced = true; ///< Whether the video is interlaced.
    std::optional<quint16> firstSequence; ///< The first sequence number, or random.
};

/// @brief A network session: a source of reassembled, decrypted packets, audio and video,
///        and a sink for the backchannel (key-frame requests and input events). Lives on the
///        network service's thread.
///
/// The sender is simulated: 20 ms of audio every 20 ms, 30 frames a second, with a key frame
/// every 60 frames or when asked for. Packets are lost and delayed as the settings say, but
/// each stream stays in order, as reassembly leaves it. Its timers only say when to look:
/// each tick sends what has been captured by then, as a capture device's buffer would hold
/// it, so a tick missed while the thread was busy delays packets but doesn't shift the
/// capture times of all that follow.
class NetworkSession : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int session READ id CONSTANT)
    Q_PROPERTY(qint64 packetsSent READ packetsSent)
    Q_PROPERTY(qint64 packetsLost READ packetsLost)
    Q_PROPERTY(qint64 keyFrameRequests READ keyFrameRequests)
    Q_PROPERTY(qint64 inputs READ inputs)

public:
    /// @brief Session @p context.id, sending as @p settings say. Not started.
    NetworkSession(const SessionContext &context, const SessionSettings &settings,
                   QObject *parent = nullptr);

    /// @brief Its number.
    int id() const { return m_context.id; }
    /// @brief Packets sent, lost ones included.
    qint64 packetsSent() const { return m_sent.load(); }
    /// @brief Packets lost on the way.
    qint64 packetsLost() const { return m_lost.load(); }
    /// @brief Key frames asked for.
    qint64 keyFrameRequests() const { return m_keyRequests.load(); }
    /// @brief Input events received from the window.
    qint64 inputs() const { return m_inputs.load(); }

public Q_SLOTS:
    /// @brief Starts sending.
    void start();
    /// @brief Stops sending; nothing is emitted after it returns.
    void stop();
    /// @brief The backchannel: a picture loss indication. The next frame is a key frame.
    void requestKeyFrame();
    /// @brief The backchannel: an input event from the window, at @p position.
    void input(QPointF position);

Q_SIGNALS:
    /// @brief An audio packet arrived.
    void audioPacket(const Player::Media &packet);
    /// @brief A video packet arrived.
    void videoPacket(const Player::Media &packet);

private:
    /// @brief Sends the audio captured since the last packet, 20 ms to a packet.
    void sendAudio();
    /// @brief Sends the frames captured since the last one.
    void sendVideo();
    /// @brief Sends the next 20 ms of audio.
    void sendAudioPacket();
    /// @brief Sends the next frame.
    void sendVideoFrame();
    /// @brief Delivers @p packet after the network's delay, or loses it. @p lastDelivery is
    ///        when the stream's previous packet arrives, which this one may not overtake.
    void deliver(const Media &packet, qint64 &lastDelivery);

    SessionContext m_context; ///< The session.
    SessionSettings m_settings; ///< How it sends.
    QRandomGenerator m_random; ///< Loss and jitter.
    QTimer m_audioTimer; ///< Every 20 ms.
    QTimer m_videoTimer; ///< 30 times a second.
    bool m_stopped = false; ///< stop() was called.
    quint16 m_audioSequence = 0; ///< The next audio packet's.
    quint16 m_videoSequence = 0; ///< The next video packet's.
    qint64 m_startUs = 0; ///< When start() ran, on the session clock: the first capture.
    qint64 m_samples = 0; ///< Audio samples sent.
    quint32 m_frames = 0; ///< Frames sent.
    bool m_keyRequested = false; ///< The next frame is a key frame.
    qint64 m_lastAudioDelivery = 0; ///< When the last audio packet arrives.
    qint64 m_lastVideoDelivery = 0; ///< When the last video packet arrives.
    std::atomic<qint64> m_sent{ 0 }; ///< Packets sent.
    std::atomic<qint64> m_lost{ 0 }; ///< Packets lost.
    std::atomic<qint64> m_keyRequests{ 0 }; ///< Key frames asked for.
    std::atomic<qint64> m_inputs{ 0 }; ///< Input events received.
};

/// @brief The network service: owns the sessions, on a thread of its own.
class NetworkService : public QObject
{
    Q_OBJECT

public:
    /// @brief The service, not yet on its thread.
    NetworkService();

    /// @brief Opens session @p context.id. On the service's thread.
    NetworkSession *open(const SessionContext &context, const SessionSettings &settings);
    /// @brief Closes @p session: stops and deletes it. On the service's thread.
    void close(NetworkSession *session);
};

} // namespace Player
