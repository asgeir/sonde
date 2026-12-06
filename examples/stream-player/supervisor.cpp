/// @file supervisor.cpp
/// @brief The supervisor and its sessions.

#include "supervisor.h"

#include "stages.h"

#include <QtCore/QMutex>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSemaphore>
#include <QtCore/QThreadPool>

namespace Player {

// SessionHandle

SessionHandle::SessionHandle(const SessionContext &context, NetworkSession *network,
                             const PipelineSpec &audio, const PipelineSpec &video, QObject *parent)
    : QObject(parent),
      m_context(context),
      m_network(network),
      m_audio(std::make_unique<Pipeline>(context, audio, network)),
      m_video(std::make_unique<Pipeline>(context, video, network))
{
    setObjectName(QStringLiteral("session%1").arg(context.id));
    connect(m_audio.get(), &Pipeline::changed, this, &SessionHandle::pipelinesChanged);
    connect(m_video.get(), &Pipeline::changed, this, &SessionHandle::pipelinesChanged);
    m_stats.setInterval(200);
    connect(&m_stats, &QTimer::timeout, this, &SessionHandle::statsChanged);
    m_stats.start();
}

SessionHandle::~SessionHandle()
{
    stop();
}

void SessionHandle::stop()
{
    m_stats.stop();
    m_audio->stop();
    m_video->stop();
}

QString SessionHandle::audioPipeline() const
{
    return m_audio->description();
}

QString SessionHandle::videoPipeline() const
{
    return m_video->description();
}

QObject *SessionHandle::renderer() const
{
    return m_video->find(QStringLiteral("render"));
}

const AudioDevice *SessionHandle::device() const
{
    return qobject_cast<const AudioDevice *>(m_audio->find(QStringLiteral("device")));
}

const Renderer *SessionHandle::renderStage() const
{
    return qobject_cast<const Renderer *>(m_video->find(QStringLiteral("render")));
}

qint64 SessionHandle::packetsSent() const
{
    return m_network->packetsSent();
}

qint64 SessionHandle::packetsLost() const
{
    return m_network->packetsLost();
}

qint64 SessionHandle::keyFrameRequests() const
{
    return m_network->keyFrameRequests();
}

qint64 SessionHandle::inputs() const
{
    return m_network->inputs();
}

qint64 SessionHandle::framesShown() const
{
    const Renderer *r = renderStage();
    return r != nullptr ? r->processed() : 0;
}

double SessionHandle::videoLateMs() const
{
    const Renderer *r = renderStage();
    return r != nullptr ? r->lateMs() : 0;
}

qint64 SessionHandle::audioPlayedMs() const
{
    const AudioDevice *d = device();
    return d != nullptr ? d->playedMs() : 0;
}

qint64 SessionHandle::underruns() const
{
    const AudioDevice *d = device();
    return d != nullptr ? d->underruns() : 0;
}

qint64 SessionHandle::misordered() const
{
    const AudioDevice *d = device();
    return d != nullptr ? d->misordered() : 0;
}

double SessionHandle::audioLevel() const
{
    const AudioDevice *d = device();
    return d != nullptr ? d->level() : 0;
}

double SessionHandle::audioLateMs() const
{
    const AudioDevice *d = device();
    return d != nullptr ? d->lateMs() : 0;
}

double SessionHandle::avOffsetMs() const
{
    return audioLateMs() - videoLateMs();
}

QString SessionHandle::insertStage(const QString &line, int index, const QString &stage)
{
    Pipeline *pipeline = nullptr;
    if (line == QLatin1String("audio")) {
        pipeline = m_audio.get();
    } else if (line == QLatin1String("video")) {
        pipeline = m_video.get();
    } else {
        return QStringLiteral("the pipeline is \"audio\" or \"video\"");
    }
    QString error;
    const std::optional<StageSpec> spec = PipelineSpec::parseStage(stage, &error);
    if (!spec)
        return error;
    return pipeline->insert(index, *spec);
}

void SessionHandle::sendInput(double x, double y)
{
    QMetaObject::invokeMethod(m_network, &NetworkSession::input, Qt::QueuedConnection,
                              QPointF(x, y));
}

void SessionHandle::requestKeyFrame()
{
    QMetaObject::invokeMethod(m_network, &NetworkSession::requestKeyFrame, Qt::QueuedConnection);
}

// Supervisor

QString Supervisor::defaultAudio()
{
    return QStringLiteral("audio: depacketize ! decode ! resample 48000 ! queue ! device");
}

QString Supervisor::defaultVideo()
{
    return QStringLiteral(
            "video: depacketize ! decode ! deinterlace ! scale 640x360 ! buffer ! render");
}

Supervisor::Supervisor(QObject *parent) : QObject(parent), m_service(new NetworkService)
{
    setObjectName(QStringLiteral("supervisor"));
    registerTypes();
    m_service->moveToThread(&m_networkThread);
    m_networkThread.start();
    m_threadWatch.setInterval(200);
    connect(&m_threadWatch, &QTimer::timeout, this, [this] {
        if (threadsRunning() != m_lastThreads) {
            m_lastThreads = threadsRunning();
            Q_EMIT threadsRunningChanged();
        }
    });
    m_threadWatch.start();
    qCInfo(lcSupervisor) << "network service started";
}

Supervisor::~Supervisor()
{
    while (!m_sessions.isEmpty())
        closeSession(m_sessions.constFirst()->id());
    QMetaObject::invokeMethod(
            m_service, [this] { delete m_service; }, Qt::BlockingQueuedConnection);
    m_networkThread.quit();
    m_networkThread.wait();
}

QList<QObject *> Supervisor::sessions() const
{
    QList<QObject *> list;
    for (SessionHandle *s : m_sessions)
        list << s;
    return list;
}

QObjectList Supervisor::workerObjects() const
{
    QObjectList out{ m_service };
    for (const SessionHandle *s : m_sessions) {
        out << s->network();
        for (Pipeline *p : { s->audio(), s->video() }) {
            if (!p)
                continue;
            out << p;
            for (Stage *stage : p->stages())
                out << stage;
        }
    }
    return out;
}

SessionHandle *Supervisor::session(int id) const
{
    for (SessionHandle *s : m_sessions) {
        if (s->id() == id)
            return s;
    }
    return nullptr;
}

void Supervisor::fail(const QString &error)
{
    m_lastError = error;
    qCWarning(lcSupervisor) << error;
    Q_EMIT lastErrorChanged();
}

int Supervisor::openSession()
{
    QString error;
    const std::optional<PipelineSpec> audio = PipelineSpec::parse(m_audioPipeline, &error);
    if (!audio) {
        fail(QStringLiteral("the audio pipeline: %1").arg(error));
        return 0;
    }
    const std::optional<PipelineSpec> video = PipelineSpec::parse(m_videoPipeline, &error);
    if (!video) {
        fail(QStringLiteral("the video pipeline: %1").arg(error));
        return 0;
    }
    SessionContext context;
    context.id = m_nextId++;
    context.playoutDelay = static_cast<qint64>(m_playoutDelayMs) * 1000;
    context.decodeCost = m_decodeCost;
    context.key = static_cast<quint8>(
            QRandomGenerator(static_cast<quint32>(m_seed + context.id)).bounded(1, 256));
    SessionSettings settings;
    settings.seed = static_cast<quint32>(m_seed + context.id);
    settings.jitterMs = m_jitterMs;
    settings.lossPercent = m_lossPercent;
    if (m_firstSequence >= 0)
        settings.firstSequence = static_cast<quint16>(m_firstSequence);

    NetworkSession *network = nullptr;
    QMetaObject::invokeMethod(
            m_service, [&] { network = m_service->open(context, settings); },
            Qt::BlockingQueuedConnection);
    auto *handle = new SessionHandle(context, network, *audio, *video, this);
    QMetaObject::invokeMethod(network, &NetworkSession::start, Qt::QueuedConnection);
    m_sessions << handle;
    qCInfo(lcSupervisor) << "session" << context.id << "opened:" << handle->audioPipeline() << "and"
                         << handle->videoPipeline();
    Q_EMIT sessionsChanged();
    return context.id;
}

void Supervisor::stallWithPool(int ms)
{
    QMutex lock;
    QSemaphore done;
    lock.lock();
    QThreadPool::globalInstance()->start([&lock, &done] {
        {
            const QMutexLocker locker(&lock);
        }
        done.release();
    });
    // The task waits for the lock, and this thread for the task: neither moves until the
    // wait runs out.
    if (!done.tryAcquire(1, qBound(0, ms, 60000))) {
        lock.unlock();
        done.acquire();
        return;
    }
    lock.unlock();
}

bool Supervisor::closeSession(int id)
{
    SessionHandle *handle = session(id);
    if (handle == nullptr) {
        fail(QStringLiteral("there is no session %1").arg(id));
        return false;
    }
    m_sessions.removeOne(handle);
    Q_EMIT sessionsChanged();
    // The sender stops first, on its thread, so that nothing is delivered while the
    // pipelines stop; then the pipelines, from the network to the sinks.
    NetworkSession *network = handle->network();
    QMetaObject::invokeMethod(network, &NetworkSession::stop, Qt::BlockingQueuedConnection);
    handle->stop();
    QMetaObject::invokeMethod(
            m_service, [this, network] { m_service->close(network); },
            Qt::BlockingQueuedConnection);
    handle->deleteLater(); // the window may still hold it
    qCInfo(lcSupervisor) << "session" << id << "closed";
    return true;
}

} // namespace Player
