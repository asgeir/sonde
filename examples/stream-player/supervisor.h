#pragma once

/// @file supervisor.h
/// @brief The supervisor, on the main thread: starts the network service, opens and closes
///        sessions, and gives the window what it shows (design 0057).

#include "media.h"
#include "network.h"
#include "pipeline.h"

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtQml/QQmlEngine>

#include <memory>

namespace Player {

class Renderer;

/// @brief One open session, as the window sees it: its pipelines and what they measure.
class SessionHandle : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Sessions are opened by the supervisor")
    Q_PROPERTY(int session READ id CONSTANT)
    Q_PROPERTY(QString audioPipeline READ audioPipeline NOTIFY pipelinesChanged)
    Q_PROPERTY(QString videoPipeline READ videoPipeline NOTIFY pipelinesChanged)
    Q_PROPERTY(QObject *renderer READ renderer CONSTANT)
    Q_PROPERTY(qint64 packetsSent READ packetsSent NOTIFY statsChanged)
    Q_PROPERTY(qint64 packetsLost READ packetsLost NOTIFY statsChanged)
    Q_PROPERTY(qint64 keyFrameRequests READ keyFrameRequests NOTIFY statsChanged)
    Q_PROPERTY(qint64 inputs READ inputs NOTIFY statsChanged)
    Q_PROPERTY(qint64 framesShown READ framesShown NOTIFY statsChanged)
    Q_PROPERTY(double videoLateMs READ videoLateMs NOTIFY statsChanged)
    Q_PROPERTY(qint64 audioPlayedMs READ audioPlayedMs NOTIFY statsChanged)
    Q_PROPERTY(qint64 underruns READ underruns NOTIFY statsChanged)
    Q_PROPERTY(qint64 misordered READ misordered NOTIFY statsChanged)
    Q_PROPERTY(double audioLevel READ audioLevel NOTIFY statsChanged)
    Q_PROPERTY(double audioLateMs READ audioLateMs NOTIFY statsChanged)
    Q_PROPERTY(double avOffsetMs READ avOffsetMs NOTIFY statsChanged)

public:
    /// @brief The handle of session @p context.id, with its network session and pipelines.
    SessionHandle(const SessionContext &context, NetworkSession *network, const PipelineSpec &audio,
                  const PipelineSpec &video, QObject *parent);
    ~SessionHandle() override;

    /// @brief Its number.
    int id() const { return m_context.id; }
    /// @brief The audio pipeline's description.
    QString audioPipeline() const;
    /// @brief The video pipeline's description.
    QString videoPipeline() const;
    /// @brief The video pipeline's renderer, for a FrameView.
    QObject *renderer() const;
    /// @brief The network session.
    NetworkSession *network() const { return m_network; }
    /// @brief The audio pipeline.
    Pipeline *audio() const { return m_audio.get(); }
    /// @brief The video pipeline.
    Pipeline *video() const { return m_video.get(); }

    qint64 packetsSent() const; ///< Packets the sender sent.
    qint64 packetsLost() const; ///< Packets lost on the way.
    qint64 keyFrameRequests() const; ///< Key frames asked for.
    qint64 inputs() const; ///< Input events the sender received.
    qint64 framesShown() const; ///< Frames the renderer showed.
    double videoLateMs() const; ///< How late the last frame was shown.
    qint64 audioPlayedMs() const; ///< Audio played.
    qint64 underruns() const; ///< Times the device found no audio.
    qint64 misordered() const; ///< Audio buffers played out of order.
    double audioLevel() const; ///< The audio's level, 0 to 1.
    double audioLateMs() const; ///< How late the audio playing is.
    double avOffsetMs() const; ///< Audio lateness minus video lateness.

    /// @brief Inserts @p stage (such as "gain -6") before stage @p index of the "audio" or
    ///        "video" pipeline (@p line), while it runs.
    /// @return An error message, or empty.
    Q_INVOKABLE QString insertStage(const QString &line, int index, const QString &stage);
    /// @brief Sends an input event at @p x, @p y to the sender, over the backchannel.
    Q_INVOKABLE void sendInput(double x, double y);
    /// @brief Asks the sender for a key frame.
    Q_INVOKABLE void requestKeyFrame();

    /// @brief Stops the pipelines. The network session must have stopped.
    void stop();

Q_SIGNALS:
    /// @brief A stage was inserted.
    void pipelinesChanged();
    /// @brief The measurements were read again (five times a second).
    void statsChanged();

private:
    /// @brief The audio device, or nullptr once stopped.
    const class AudioDevice *device() const;
    /// @brief The renderer, or nullptr once stopped.
    const Renderer *renderStage() const;

    SessionContext m_context; ///< The session.
    NetworkSession *m_network; ///< On the network thread.
    std::unique_ptr<Pipeline> m_audio; ///< The audio pipeline.
    std::unique_ptr<Pipeline> m_video; ///< The video pipeline.
    QTimer m_stats; ///< Five times a second.
};

/// @brief Starts the network service, and opens and closes sessions.
class Supervisor : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The application has one supervisor")
    Q_PROPERTY(QList<QObject *> sessions READ sessions NOTIFY sessionsChanged)
    Q_PROPERTY(int threadsRunning READ threadsRunning NOTIFY threadsRunningChanged)
    Q_PROPERTY(QString audioPipeline MEMBER m_audioPipeline NOTIFY settingsChanged)
    Q_PROPERTY(QString videoPipeline MEMBER m_videoPipeline NOTIFY settingsChanged)
    Q_PROPERTY(int jitterMs MEMBER m_jitterMs NOTIFY settingsChanged)
    Q_PROPERTY(double lossPercent MEMBER m_lossPercent NOTIFY settingsChanged)
    Q_PROPERTY(int decodeCostUs MEMBER m_decodeCost NOTIFY settingsChanged)
    Q_PROPERTY(int playoutDelayMs MEMBER m_playoutDelayMs NOTIFY settingsChanged)
    Q_PROPERTY(int seed MEMBER m_seed NOTIFY settingsChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    /// @brief The default audio pipeline.
    static QString defaultAudio();
    /// @brief The default video pipeline.
    static QString defaultVideo();

    /// @brief Starts the network service on its thread.
    explicit Supervisor(QObject *parent = nullptr);
    ~Supervisor() override;

    /// @brief The open sessions, as SessionHandles.
    QList<QObject *> sessions() const;
    /// @brief Threads the player started and that are running.
    int threadsRunning() const { return ThreadCount::running(); }
    /// @brief Why the last openSession() or closeSession() failed.
    QString lastError() const { return m_lastError; }
    /// @brief The session numbered @p id, or nullptr.
    SessionHandle *session(int id) const;
    /// @brief The objects that do the work, which aren't children of anything here: the
    ///        network service, and for each session its network session, its pipelines and
    ///        their stages. Many live on threads of their own. main() hands them to Sonde.
    QObjectList workerObjects() const;

    /// @brief Opens a session with the current settings.
    /// @return Its number, or 0 with lastError set.
    Q_INVOKABLE int openSession();
    /// @brief Closes session @p id.
    /// @return Whether there was one.
    Q_INVOKABLE bool closeSession(int id);
    /// @brief Deadlocks the main thread with a thread of the global pool for @p ms: holds a
    ///        lock the pool's task needs while it waits for that task (design 0061). For
    ///        seeing how Sonde shows a deadlock; then both carry on.
    Q_INVOKABLE void stallWithPool(int ms);
    /// @brief Sets the first sequence number of the sessions opened next, for testing the
    ///        wrap at 65536; -1 for random.
    void setFirstSequence(int sequence) { m_firstSequence = sequence; }

Q_SIGNALS:
    /// @brief A session opened or closed.
    void sessionsChanged();
    /// @brief The thread count changed.
    void threadsRunningChanged();
    /// @brief A setting changed.
    void settingsChanged();
    /// @brief lastError changed.
    void lastErrorChanged();

private:
    /// @brief Sets lastError to @p error.
    void fail(const QString &error);

    EventLoopThread m_networkThread{ QStringLiteral("network") }; ///< The service's thread.
    NetworkService *m_service; ///< On m_networkThread.
    QList<SessionHandle *> m_sessions; ///< Open.
    int m_nextId = 1; ///< The next session's number.
    QString m_audioPipeline = defaultAudio(); ///< For sessions opened next.
    QString m_videoPipeline = defaultVideo(); ///< For sessions opened next.
    int m_jitterMs = 10; ///< For sessions opened next.
    double m_lossPercent = 0.5; ///< For sessions opened next.
    int m_decodeCost = 1000; ///< For sessions opened next.
    int m_playoutDelayMs = 150; ///< For sessions opened next.
    int m_seed = 1; ///< For sessions opened next, plus the session's number.
    int m_firstSequence = -1; ///< For sessions opened next.
    QString m_lastError; ///< Why the last call failed.
    QTimer m_threadWatch; ///< Reads the thread count.
    int m_lastThreads = 0; ///< What it read last.
};

} // namespace Player
