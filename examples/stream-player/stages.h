#pragma once

/// @file stages.h
/// @brief The pipeline's stages: what each does, and the thread it runs on (design 0057).

#include "media.h"

#include <QtCore/QMap>
#include <QtCore/QMutex>
#include <QtCore/QObject>
#include <QtCore/QQueue>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtCore/QWaitCondition>

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <thread>

namespace Player {

/// @brief One step of a pipeline: takes media in on input(), gives it on output().
///
/// Where a stage runs is its placement. A stage on the previous stage's thread is called
/// directly from whichever thread runs the stage before it; its object stays with the
/// supervisor. A stage on a thread of its own has an event loop there. A pool stage runs
/// each item as a task in its own thread pool.
class Stage : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString stage READ kind CONSTANT)
    Q_PROPERTY(QString placement READ placementName CONSTANT)
    Q_PROPERTY(qint64 processed READ processed)
    Q_PROPERTY(qint64 dropped READ dropped)

public:
    /// @brief Where a stage runs.
    enum class Placement {
        PreviousThread, ///< Called directly on the thread of the stage before it
        OwnThread, ///< On a thread of its own, with an event loop
        DecoderThread, ///< Queues its input for a thread of its own that loops on it
        Pool, ///< Each item a task in a thread pool
        Gui, ///< On the GUI thread
    };

    /// @brief A stage of kind @p kind (its name in a pipeline description), placed @p placement.
    Stage(QString kind, Placement placement, const SessionContext &context);

    /// @brief Its name in a pipeline description, such as "decode".
    QString kind() const { return m_kind; }
    /// @brief Where it runs.
    Placement placement() const { return m_placement; }
    /// @brief Where it runs, in words.
    QString placementName() const;
    /// @brief Items it has passed on (or, for a sink, consumed).
    qint64 processed() const { return m_processed.load(); }
    /// @brief Items it has dropped.
    qint64 dropped() const { return m_dropped.load(); }

    /// @brief Starts what the stage runs itself (threads, timers). Called once it is placed,
    ///        from the supervisor's thread.
    virtual void start() { }
    /// @brief Stops it and waits until nothing of it runs any more. From the supervisor's
    ///        thread; nothing reaches input() after it.
    virtual void stop() { }

public Q_SLOTS:
    /// @brief Takes one item.
    void input(const Player::Media &media) { process(media); }

Q_SIGNALS:
    /// @brief Gives one item to the next stage.
    void output(const Player::Media &media);
    /// @brief Asks the sender for a key frame (a picture loss indication, PLI).
    void keyFrameNeeded();

protected:
    /// @brief Does the stage's work on @p media, on the stage's thread.
    virtual void process(const Media &media) = 0;
    /// @brief Passes @p media on, and counts it.
    void pass(const Media &media)
    {
        ++m_processed;
        Q_EMIT output(media);
    }
    /// @brief Counts an item consumed by a sink.
    void consumed() { ++m_processed; }
    /// @brief Counts an item dropped.
    void drop() { ++m_dropped; }
    /// @brief The session.
    const SessionContext &context() const { return m_context; }

private:
    QString m_kind; ///< Its name in a description.
    Placement m_placement; ///< Where it runs.
    SessionContext m_context; ///< The session.
    std::atomic<qint64> m_processed{ 0 }; ///< Passed on or consumed.
    std::atomic<qint64> m_dropped{ 0 }; ///< Dropped.
};

/// @brief "depacketize": checks and decrypts a packet from the network.
class Depacketizer : public Stage
{
public:
    /// @brief The stage, for @p context.
    explicit Depacketizer(const SessionContext &context);

protected:
    void process(const Media &media) override;
};

class DecoderLoop;

/// @brief "decode": decodes packets on a thread of its own, which loops on a queue.
///
/// input() only queues the packet; the decoder thread takes packets from the queue and
/// passes on what it decodes. A video decoder that misses a packet drops frames until the
/// next key frame, and asks for one.
class Decoder : public Stage
{
    Q_OBJECT
    Q_PROPERTY(int queued READ queued)

public:
    /// @brief A decoder for @p context, its thread called @p threadName.
    Decoder(const SessionContext &context, const QString &threadName);
    ~Decoder() override;

    /// @brief Packets waiting to be decoded.
    int queued() const;

    void start() override;
    void stop() override;

protected:
    void process(const Media &media) override;

private:
    friend class DecoderLoop;
    /// @brief The next packet, or none once stopped or poked. Blocks until there is one;
    ///        @p poked says it returned for poke().
    std::optional<Media> take(bool *poked);
    /// @brief Makes take() return, so that the decoder thread pumps its port (design 0062).
    ///        From any thread.
    void poke();
    /// @brief Decodes @p packet and passes on the result. On the decoder thread.
    void decode(const Media &packet);
    /// @brief Decoded audio for @p packet.
    Media decodeAudio(const Media &packet) const;
    /// @brief A decoded frame for @p packet.
    Media decodeVideo(const Media &packet) const;

    static constexpr int MaxQueued = 64; ///< Packets that may wait; more are dropped.
    mutable QMutex m_mutex; ///< Guards the queue and m_stopping.
    QWaitCondition m_wake; ///< A packet arrived, or stop.
    QQueue<Media> m_queue; ///< Waiting packets.
    bool m_stopping = false; ///< stop() was called.
    bool m_poked = false; ///< poke() was called.
    std::unique_ptr<DecoderLoop> m_thread; ///< The decoder thread.
    // Decoder thread only:
    qint64 m_decoded = 0; ///< Packets decoded.
    qint64 m_extraCostUs = 0; ///< Extra work per packet: a slower decoder, set through Sonde.
    int m_expected = -1; ///< The sequence number expected next, or -1 before the first.
    bool m_waitingForKey = true; ///< Video: frames are dropped until a key frame.
    qint64 m_lastKeyRequest = -1000000; ///< When a key frame was last asked for.
};

/// @brief "resample RATE": converts audio to RATE samples per second.
class Resampler : public Stage
{
public:
    /// @brief The stage, converting to @p rate.
    Resampler(const SessionContext &context, int rate);

protected:
    void process(const Media &media) override;

private:
    int m_rate; ///< Samples per second out.
};

/// @brief "gain DB": changes the audio's level by DB decibels.
class Gain : public Stage
{
public:
    /// @brief The stage, changing the level by @p decibels.
    Gain(const SessionContext &context, double decibels);

protected:
    void process(const Media &media) override;

private:
    float m_factor; ///< What each sample is multiplied by.
};

/// @brief "deinterlace": combines an interlaced frame's two fields.
class Deinterlacer : public Stage
{
public:
    /// @brief The stage.
    explicit Deinterlacer(const SessionContext &context);

protected:
    void process(const Media &media) override;
};

/// @brief "scale WxH": scales frames, each as a task in the stage's own thread pool.
///        Frames may come out of order; the video buffer puts them back in order.
class Scaler : public Stage
{
public:
    /// @brief The stage, scaling to @p size.
    Scaler(const SessionContext &context, QSize size);

    void stop() override;

protected:
    void process(const Media &media) override;

private:
    QSize m_size; ///< The size out.
    QThreadPool m_pool; ///< The stage's tasks.
};

/// @brief "overlay TEXT": draws TEXT on each frame.
class Overlay : public Stage
{
public:
    /// @brief The stage, drawing @p text.
    Overlay(const SessionContext &context, QString text);

protected:
    void process(const Media &media) override;

private:
    QString m_text; ///< What is drawn.
    QImage m_image; ///< The text, drawn once.
};

/// @brief "tap": counts what passes, and passes it on unchanged.
class Tap : public Stage
{
public:
    /// @brief The stage.
    explicit Tap(const SessionContext &context);

    /// @brief The level of the last decoded audio that passed, 0 to 1 (its RMS), or -1 if
    ///        none has. Read from any thread: what reaches the device depends on its timing,
    ///        what passes here doesn't.
    double level() const { return m_levelPermille.load() / 1000.0; }

protected:
    void process(const Media &media) override;

private:
    std::atomic<int> m_levelPermille{ -1000 }; ///< level() in thousandths.
};

/// @brief "queue": puts decoded audio in playback order, on a thread of its own, and hands
///        each buffer on shortly before it is due.
class AudioQueue : public Stage
{
    Q_OBJECT
    Q_PROPERTY(int queued READ queued)
    Q_PROPERTY(qint64 droppedLate READ droppedLate)

public:
    /// @brief The stage.
    explicit AudioQueue(const SessionContext &context);

    /// @brief Buffers waiting.
    int queued() const { return m_count.load(); }

    /// @brief Of the buffers dropped, those due more than 100 ms before they could go on:
    ///        the device couldn't keep up in real time. The others came after a later
    ///        buffer had played, or didn't fit.
    qint64 droppedLate() const { return m_droppedLate.load(); }

    void start() override;
    void stop() override;

protected:
    void process(const Media &media) override;

private:
    /// @brief Hands on the buffers that are due.
    void release();

    /// @brief Microseconds ahead of time a buffer goes on, so that the device always has the
    ///        next one; the device starts each when it is due.
    static constexpr qint64 Lead = 40000;
    static constexpr int MaxQueued = 200; ///< Buffers that may wait; the oldest is dropped.
    QTimer *m_timer = nullptr; ///< Calls release(); on the queue's thread.
    QMap<qint64, Media> m_buffers; ///< Waiting, by extended sequence number.
    qint64 m_highest = -1; ///< The highest extended sequence number seen.
    qint64 m_released = -1; ///< The extended sequence number last handed on.
    std::atomic<int> m_count{ 0 }; ///< m_buffers.size(), for other threads.
    std::atomic<qint64> m_droppedLate{ 0 }; ///< Dropped for being too late to play.
};

/// @brief "device": plays audio, as a sound card's callback would, on a thread that has no
///        event loop and no Qt.
///
/// Every 10 ms the device thread takes 10 ms of samples from a lock-free ring, which the
/// stage before fills. A buffer starts when it is due, so the ring may hold buffers ahead.
/// It plays by counting samples, and keeps the level and how late it plays against the
/// session clock.
class AudioDevice : public Stage
{
    Q_OBJECT
    Q_PROPERTY(qint64 playedMs READ playedMs)
    Q_PROPERTY(qint64 underruns READ underruns)
    Q_PROPERTY(qint64 misordered READ misordered)
    Q_PROPERTY(double level READ level)
    Q_PROPERTY(double lateMs READ lateMs)

public:
    /// @brief A device for @p context, its thread called @p threadName.
    AudioDevice(const SessionContext &context, QString threadName);
    ~AudioDevice() override;

    /// @brief Milliseconds of audio played.
    qint64 playedMs() const { return m_playedUs.load() / 1000; }
    /// @brief Ticks that found no audio, once playing had started.
    qint64 underruns() const { return m_underruns.load(); }
    /// @brief Buffers that came earlier in time than the one before them.
    qint64 misordered() const { return m_misordered.load(); }
    /// @brief The level of the last tick, 0 to 1.
    double level() const { return m_level.load() / 1000.0; }
    /// @brief How late the audio now playing is, against when it was due.
    double lateMs() const { return static_cast<double>(m_lateUs.load()) / 1000.0; }

    void start() override;
    void stop() override;

protected:
    void process(const Media &media) override;

private:
    /// @brief The device thread.
    void run();
    /// @brief Plays one tick of @p us microseconds.
    void tick(qint64 us);

    static constexpr int RingSize = 64; ///< Buffers the ring holds.
    std::array<std::atomic<Media *>, RingSize>
            m_ring{ }; ///< Filled by process(), emptied by run().
    std::atomic<int> m_write{ 0 }; ///< Next slot to fill (producer only).
    std::atomic<int> m_read{ 0 }; ///< Next slot to empty (device thread only).
    QString m_threadName; ///< The device thread's name.
    std::thread m_thread; ///< The device thread.
    std::atomic<bool> m_stopping{ false }; ///< stop() was called.
    // Device thread only:
    Media *m_current = nullptr; ///< The buffer playing.
    qsizetype m_position = 0; ///< The next sample of it.
    qint64 m_lastPts = -1; ///< The pts of the buffer before.
    bool m_started = false; ///< A buffer has played.
    // Read from any thread:
    std::atomic<qint64> m_playedUs{ 0 }; ///< Audio played.
    std::atomic<qint64> m_underruns{ 0 }; ///< Ticks without audio.
    std::atomic<qint64> m_misordered{ 0 }; ///< Buffers out of order.
    std::atomic<int> m_level{ 0 }; ///< Level, in thousandths.
    std::atomic<qint64> m_lateUs{ 0 }; ///< Lateness, in microseconds.
};

/// @brief "buffer": holds decoded frames, on a thread of its own, in time order, and hands
///        each on just before it is due to be shown.
class VideoBuffer : public Stage
{
    Q_OBJECT
    Q_PROPERTY(int buffered READ buffered)

public:
    /// @brief The stage.
    explicit VideoBuffer(const SessionContext &context);

    /// @brief Frames waiting.
    int buffered() const { return m_count.load(); }

    void start() override;
    void stop() override;

protected:
    void process(const Media &media) override;

private:
    /// @brief Hands on the frames that are due.
    void release();

    static constexpr qint64 Lead = 5000; ///< Microseconds ahead of time a frame goes on.
    static constexpr int MaxBuffered = 30; ///< Frames that may wait; the oldest is dropped.
    QTimer *m_timer = nullptr; ///< Calls release(); on the buffer's thread.
    QMultiMap<qint64, Media> m_frames; ///< Waiting, by pts.
    qint64 m_lastPts = -1; ///< The pts last handed on.
    std::atomic<int> m_count{ 0 }; ///< m_frames.size(), for other threads.
};

/// @brief "render": shows frames, on the GUI thread.
class Renderer : public Stage
{
    Q_OBJECT
    Q_PROPERTY(qint64 framesShown READ processed NOTIFY frameChanged)
    Q_PROPERTY(double lateMs READ lateMs NOTIFY frameChanged)

public:
    /// @brief The stage.
    explicit Renderer(const SessionContext &context);

    /// @brief The frame showing.
    QImage frame() const { return m_frame; }
    /// @brief How late the frame showing was, against when it was due.
    double lateMs() const { return static_cast<double>(m_lateUs) / 1000.0; }

Q_SIGNALS:
    /// @brief A new frame is showing.
    void frameChanged();

protected:
    void process(const Media &media) override;

private:
    QImage m_frame; ///< Showing.
    qint64 m_lateUs = 0; ///< How late it was.
};

} // namespace Player
