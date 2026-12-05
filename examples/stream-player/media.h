#pragma once

/// @file media.h
/// @brief What flows through the pipeline, the session clock, and the threads the player
///        starts (design 0057).

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QLoggingCategory>
#include <QtCore/QMetaType>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtGui/QImage>

#include <atomic>
#include <chrono>
#include <optional>

Q_DECLARE_LOGGING_CATEGORY(lcNet)
Q_DECLARE_LOGGING_CATEGORY(lcDecode)
Q_DECLARE_LOGGING_CATEGORY(lcAudio)
Q_DECLARE_LOGGING_CATEGORY(lcVideo)
Q_DECLARE_LOGGING_CATEGORY(lcSupervisor)

namespace Player {

/// @brief One item on its way through a pipeline: a packet from the network, a buffer of
///        decoded audio, or a decoded video frame.
struct Media
{
    /// @brief What the item is.
    enum class Kind { AudioPacket, VideoPacket, Audio, Video };

    Kind kind = Kind::AudioPacket; ///< What it is.
    quint16 sequence = 0; ///< The packet's sequence number; wraps at 65536, as RTP's does.
    qint64 pts = 0; ///< When it was captured, on the session clock, in microseconds.
    bool key = false; ///< Video: a key frame, which decodes without the frames before it.
    bool interlaced = false; ///< Video: the frame's two fields are not yet combined.
    int sampleRate = 0; ///< Audio: samples per second.
    QByteArray payload; ///< Packets: the bytes as the network delivered them.
    QList<float> samples; ///< Audio: the samples, mono.
    QImage frame; ///< Video: the picture.

    /// @brief Whether this is audio, as a packet or decoded.
    bool isAudio() const { return kind == Kind::AudioPacket || kind == Kind::Audio; }
    /// @brief Whether this is still a packet, not yet decoded.
    bool isPacket() const { return kind == Kind::AudioPacket || kind == Kind::VideoPacket; }
};

/// @brief A session's clock: microseconds since the session opened. Copies share the start,
///        and reading it is safe from any thread.
class SessionClock
{
public:
    /// @brief A clock that starts now.
    SessionClock() : m_start(std::chrono::steady_clock::now()) { }
    /// @brief Microseconds since the session opened.
    qint64 now() const
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                       std::chrono::steady_clock::now() - m_start)
                .count();
    }

private:
    std::chrono::steady_clock::time_point m_start; ///< When the session opened.
};

/// @brief What every stage of a session knows about it.
struct SessionContext
{
    int id = 0; ///< The session's number, from 1.
    SessionClock clock; ///< The session clock.
    qint64 playoutDelay = 150000; ///< Microseconds from capture to playing or showing.
    int decodeCost = 1500; ///< Microseconds of work to decode a packet; four times a key frame.
    quint8 key = 0; ///< The session's "encryption" key.
};

/// @brief Counts the threads the player starts itself and that are running: its event-loop
///        threads, decoder threads and audio devices (not the thread pool's).
class ThreadCount
{
public:
    /// @brief Threads running now.
    static int running() { return counter().load(); }
    /// @brief Call first thing in a thread the player started.
    static void enter() { ++counter(); }
    /// @brief Call last thing in it.
    static void leave() { --counter(); }

private:
    /// @brief The count.
    static std::atomic<int> &counter()
    {
        static std::atomic<int> count{ 0 };
        return count;
    }
};

/// @brief A thread with an event loop, counted while it runs. Its object name is its
///        thread name, which debuggers and the system's tools show.
class EventLoopThread : public QThread
{
public:
    /// @brief A thread called @p name (not started).
    explicit EventLoopThread(const QString &name) { setObjectName(name); }

protected:
    /// @brief Runs the event loop, counted.
    void run() override
    {
        ThreadCount::enter();
        exec();
        ThreadCount::leave();
    }
};

/// @brief What an audio packet carries: a tone, from a sample onwards.
struct AudioBody
{
    qint64 firstSample = 0; ///< The first sample's number since the session opened.
    quint16 count = 0; ///< Samples.
    quint16 frequency = 0; ///< The tone, in hertz.
    quint32 rate = 0; ///< Samples per second.
};

/// @brief What a video packet carries.
struct VideoBody
{
    quint32 frame = 0; ///< The frame's number since the session opened.
    quint32 inputs = 0; ///< Input events the sender had received from the window.
    bool interlaced = false; ///< Whether the frame is interlaced.
};

/// @brief @p body as a packet's payload, "encrypted" with @p key and with a checksum.
QByteArray packetize(const QByteArray &body, quint8 key);
/// @brief The body of @p payload, or nothing if its checksum is wrong.
std::optional<QByteArray> depacketize(const QByteArray &payload, quint8 key);
/// @brief @p body as bytes.
QByteArray encode(const AudioBody &body);
/// @brief @p body as bytes.
QByteArray encode(const VideoBody &body);
/// @brief The audio body in @p bytes.
AudioBody decodeAudioBody(const QByteArray &bytes);
/// @brief The video body in @p bytes.
VideoBody decodeVideoBody(const QByteArray &bytes);

/// @brief Names the calling thread @p name, for threads that aren't QThreads.
void nameThisThread(const QString &name);

/// @brief Registers Media for queued connections. Call once, before any pipeline starts.
void registerTypes();

} // namespace Player

Q_DECLARE_METATYPE(Player::Media)
