/// @file stages.cpp
/// @brief The pipeline's stages.

#include "stages.h"

#include <sonde/marks.h>
#include <sonde/threadport.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QMutexLocker>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QPainter>

#include <algorithm>
#include <cmath>

namespace Player {

namespace {

constexpr double Pi = 3.14159265358979323846; ///< C++17 has no std::numbers.

/// @brief Draws @p number at @p at in seven-segment digits @p height pixels high. Plain
///        rectangles, so it is safe on any thread, unlike text.
void drawNumber(QPainter &painter, QPoint at, qint64 number, int height, const QColor &color)
{
    // Segments a to g, as bits 0 to 6, for each digit.
    static constexpr std::array<int, 10> Segments = { 0x3f, 0x06, 0x5b, 0x4f, 0x66,
                                                      0x6d, 0x7d, 0x07, 0x7f, 0x6f };
    const QString digits = QString::number(number);
    const int w = height / 2;
    const int t = std::max(2, height / 8);
    const int half = height / 2;
    int x = at.x();
    for (const QChar c : digits) {
        if (c.isDigit()) {
            const auto s =
                    static_cast<unsigned>(Segments.at(static_cast<std::size_t>(c.digitValue())));
            const int y = at.y();
            const std::array<QRect, 7> rects = {
                QRect(x, y, w, t), // a
                QRect(x + w - t, y, t, half), // b
                QRect(x + w - t, y + half, t, half), // c
                QRect(x, y + height - t, w, t), // d
                QRect(x, y + half, t, half), // e
                QRect(x, y, t, half), // f
                QRect(x, y + half - t / 2, w, t), // g
            };
            for (std::size_t i = 0; i < rects.size(); ++i) {
                if ((s & (1U << i)) != 0)
                    painter.fillRect(rects.at(i), color);
            }
        } else {
            painter.fillRect(QRect(x, at.y() + half - t / 2, w, t), color); // a minus sign
        }
        x += w + t * 2;
    }
}

/// @brief Spends @p microseconds of the calling thread's time, as decoding would.
void work(qint64 microseconds)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.nsecsElapsed() < microseconds * 1000) { }
}

/// @brief The colour of session @p id's pictures.
QColor sessionColor(int id)
{
    return QColor::fromHsv((id * 67) % 360, 140, 150);
}

} // namespace

// Stage

Stage::Stage(QString kind, Placement placement, const SessionContext &context)
    : m_kind(std::move(kind)), m_placement(placement), m_context(context)
{
}

QString Stage::placementName() const
{
    switch (m_placement) {
    case Placement::PreviousThread:
        return QStringLiteral("the previous stage's thread");
    case Placement::OwnThread:
        return QStringLiteral("a thread of its own");
    case Placement::DecoderThread:
        return QStringLiteral("a decoder thread");
    case Placement::Pool:
        return QStringLiteral("a thread pool");
    case Placement::Gui:
        return QStringLiteral("the GUI thread");
    }
    return { };
}

// Depacketizer

Depacketizer::Depacketizer(const SessionContext &context)
    : Stage(QStringLiteral("depacketize"), Placement::PreviousThread, context)
{
}

void Depacketizer::process(const Media &media)
{
    const std::optional<QByteArray> body = Player::depacketize(media.payload, context().key);
    if (!body) {
        drop();
        return;
    }
    Media out = media;
    out.payload = *body;
    pass(out);
}

// Decoder

/// @brief A decoder's thread: loops on the decoder's queue, with no event loop.
class DecoderLoop : public QThread
{
public:
    /// @brief The thread of @p decoder, called @p name.
    DecoderLoop(Decoder *decoder, const QString &name) : m_decoder(decoder) { setObjectName(name); }

protected:
    /// @brief Decodes packets until the decoder stops, pumping a port for Sonde between
    ///        them (design 0062): this thread has no event loop.
    void run() override
    {
        ThreadCount::enter();
        Sonde::ThreadPort port(objectName().toStdString());
        port.setWake([decoder = m_decoder] { decoder->poke(); });
        port.addObject({ "DecoderLoop", objectName().toStdString() + ".loop",
                         [decoder = m_decoder] {
                             return Sonde::Values{ { "decoded", decoder->m_decoded },
                                                   { "waitingForKey", decoder->m_waitingForKey },
                                                   { "extraCostUs", decoder->m_extraCostUs } };
                         },
                         [decoder = m_decoder](const std::string &name, const Sonde::Value &v) {
                             const auto *us = std::get_if<std::int64_t>(&v.variant());
                             if (name != "extraCostUs" || !us || *us < 0 || *us > 1000000)
                                 return false;
                             decoder->m_extraCostUs = *us;
                             return true;
                         } });
        const std::string prefix = objectName().toStdString() + ':';
        for (;;) {
            port.pump(); // between packets, where the decoder's state is whole
            bool poked = false;
            const std::optional<Media> packet = m_decoder->take(&poked);
            if (poked)
                continue;
            if (!packet)
                break;
            // Timing marks (design 0068): how long each packet takes to decode, by packet.
            const std::string id = prefix + std::to_string(packet->sequence);
            Sonde::mark("decode.start", id);
            m_decoder->decode(*packet);
            Sonde::mark("decode.done", id);
        }
        ThreadCount::leave();
    }

private:
    Decoder *m_decoder; ///< Whose thread it is.
};

Decoder::Decoder(const SessionContext &context, const QString &threadName)
    : Stage(QStringLiteral("decode"), Placement::DecoderThread, context),
      m_thread(std::make_unique<DecoderLoop>(this, threadName))
{
}

Decoder::~Decoder()
{
    Decoder::stop();
}

int Decoder::queued() const
{
    const QMutexLocker lock(&m_mutex);
    return static_cast<int>(m_queue.size());
}

void Decoder::start()
{
    m_thread->start();
}

void Decoder::stop()
{
    {
        const QMutexLocker lock(&m_mutex);
        m_stopping = true;
        m_wake.wakeAll();
    }
    m_thread->wait();
}

void Decoder::process(const Media &media)
{
    const QMutexLocker lock(&m_mutex);
    if (m_stopping)
        return;
    if (m_queue.size() >= MaxQueued) {
        drop();
        return;
    }
    m_queue.enqueue(media);
    m_wake.wakeOne();
}

std::optional<Media> Decoder::take(bool *poked)
{
    const QMutexLocker lock(&m_mutex);
    while (m_queue.isEmpty() && !m_stopping && !m_poked)
        m_wake.wait(&m_mutex);
    if (m_stopping)
        return std::nullopt;
    if (m_poked) {
        m_poked = false;
        *poked = true;
        return std::nullopt;
    }
    return m_queue.dequeue();
}

void Decoder::poke()
{
    const QMutexLocker lock(&m_mutex);
    m_poked = true;
    m_wake.wakeOne();
}

void Decoder::decode(const Media &packet)
{
    work(static_cast<qint64>(context().decodeCost) * (packet.key ? 4 : 1) + m_extraCostUs);
    ++m_decoded;
    if (packet.isAudio()) {
        pass(decodeAudio(packet));
        return;
    }
    // A missing video packet spoils every frame after it until the next key frame.
    if (m_expected >= 0 && packet.sequence != static_cast<quint16>(m_expected)
        && !m_waitingForKey) {
        qCInfo(lcDecode) << "session" << context().id << "video packet" << m_expected
                         << "missing; waiting for a key frame";
        m_waitingForKey = true;
    }
    m_expected = static_cast<quint16>(packet.sequence + 1);
    if (m_waitingForKey && !packet.key) {
        drop();
        const qint64 now = context().clock.now();
        if (now - m_lastKeyRequest > 200000) { // at most five a second
            m_lastKeyRequest = now;
            Q_EMIT keyFrameNeeded();
        }
        return;
    }
    m_waitingForKey = false;
    pass(decodeVideo(packet));
}

Media Decoder::decodeAudio(const Media &packet) const
{
    const AudioBody body = decodeAudioBody(packet.payload);
    Media out;
    out.kind = Media::Kind::Audio;
    out.sequence = packet.sequence;
    out.pts = packet.pts;
    out.sampleRate = static_cast<int>(body.rate);
    out.samples.resize(body.count);
    const double step = 2.0 * Pi * body.frequency / std::max(1U, body.rate);
    for (int i = 0; i < body.count; ++i) {
        const auto n = static_cast<double>(body.firstSample + i);
        out.samples.replace(i, static_cast<float>(0.3 * std::sin(step * n)));
    }
    return out;
}

Media Decoder::decodeVideo(const Media &packet) const
{
    const VideoBody body = decodeVideoBody(packet.payload);
    Media out;
    out.kind = Media::Kind::Video;
    out.sequence = packet.sequence;
    out.pts = packet.pts;
    out.key = packet.key;
    out.interlaced = body.interlaced;
    QImage image(320, 180, QImage::Format_RGB32);
    image.fill(sessionColor(context().id));
    {
        QPainter painter(&image);
        const int bar = static_cast<int>((body.frame * 4) % 320);
        painter.fillRect(QRect(bar, 0, 6, 180), QColor(255, 255, 255, 90));
        drawNumber(painter, { 12, 12 }, body.frame, 40, Qt::white);
        drawNumber(painter, { 12, 70 }, packet.pts / 1000, 28, QColor(230, 230, 230));
        drawNumber(painter, { 12, 120 }, body.inputs, 20, QColor(255, 220, 120));
        if (packet.key)
            painter.fillRect(QRect(296, 8, 16, 16), QColor(120, 255, 120));
    }
    if (body.interlaced) {
        // One field a moment later than the other: every other line is shifted, as a comb.
        for (int y = 1; y < image.height(); y += 2) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            std::rotate(line, line + image.width() - 6, line + image.width());
        }
    }
    out.frame = std::move(image);
    return out;
}

// Resampler

Resampler::Resampler(const SessionContext &context, int rate)
    : Stage(QStringLiteral("resample"), Placement::PreviousThread, context), m_rate(rate)
{
}

void Resampler::process(const Media &media)
{
    if (media.sampleRate == m_rate || media.samples.isEmpty() || media.sampleRate <= 0) {
        pass(media);
        return;
    }
    const qsizetype in = media.samples.size();
    const auto out = static_cast<qsizetype>(
            std::llround(static_cast<double>(in) * m_rate / media.sampleRate));
    Media result = media;
    result.sampleRate = m_rate;
    result.samples.resize(out);
    const double ratio = static_cast<double>(media.sampleRate) / m_rate;
    for (qsizetype i = 0; i < out; ++i) {
        const double at = static_cast<double>(i) * ratio;
        const auto j = static_cast<qsizetype>(at);
        const double f = at - static_cast<double>(j);
        const float a = media.samples.at(std::min(j, in - 1));
        const float b = media.samples.at(std::min(j + 1, in - 1));
        result.samples.replace(
                i, static_cast<float>(static_cast<double>(a) + static_cast<double>(b - a) * f));
    }
    pass(result);
}

// Gain

Gain::Gain(const SessionContext &context, double decibels)
    : Stage(QStringLiteral("gain"), Placement::PreviousThread, context),
      m_factor(static_cast<float>(std::pow(10.0, decibels / 20.0)))
{
}

void Gain::process(const Media &media)
{
    Media out = media;
    for (float &s : out.samples)
        s *= m_factor;
    pass(out);
}

// Deinterlacer

Deinterlacer::Deinterlacer(const SessionContext &context)
    : Stage(QStringLiteral("deinterlace"), Placement::PreviousThread, context)
{
}

void Deinterlacer::process(const Media &media)
{
    if (!media.interlaced) {
        pass(media);
        return;
    }
    Media out = media;
    QImage &image = out.frame;
    // Each odd line becomes the average of the even lines either side of it.
    for (int y = 1; y < image.height(); y += 2) {
        const auto *above = reinterpret_cast<const QRgb *>(image.constScanLine(y - 1));
        const auto *below = reinterpret_cast<const QRgb *>(
                image.constScanLine(std::min(y + 1, image.height() - 2)));
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            line[x] = qRgb((qRed(above[x]) + qRed(below[x])) / 2,
                           (qGreen(above[x]) + qGreen(below[x])) / 2,
                           (qBlue(above[x]) + qBlue(below[x])) / 2);
        }
    }
    out.interlaced = false;
    pass(out);
}

// Scaler

Scaler::Scaler(const SessionContext &context, QSize size)
    : Stage(QStringLiteral("scale"), Placement::Pool, context), m_size(size)
{
    m_pool.setMaxThreadCount(2);
}

void Scaler::stop()
{
    m_pool.waitForDone();
}

void Scaler::process(const Media &media)
{
    m_pool.start([this, media] {
        Media out = media;
        out.frame = media.frame.scaled(m_size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        pass(out);
    });
}

// Overlay

Overlay::Overlay(const SessionContext &context, QString text)
    : Stage(QStringLiteral("overlay"), Placement::PreviousThread, context), m_text(std::move(text))
{
    // Drawn once, here on the GUI thread: drawing text on a worker thread isn't safe on
    // every platform.
    QFont font;
    font.setPixelSize(14);
    const QFontMetrics metrics(font);
    m_image = QImage(metrics.horizontalAdvance(m_text) + 8, metrics.height() + 4,
                     QImage::Format_ARGB32_Premultiplied);
    m_image.fill(QColor(0, 0, 0, 140));
    QPainter painter(&m_image);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(QPoint(4, metrics.ascent() + 2), m_text);
}

void Overlay::process(const Media &media)
{
    Media out = media;
    {
        QPainter painter(&out.frame);
        painter.drawImage(QPoint(4, out.frame.height() - m_image.height() - 4), m_image);
    }
    pass(out);
}

// Tap

Tap::Tap(const SessionContext &context)
    : Stage(QStringLiteral("tap"), Placement::PreviousThread, context)
{
}

void Tap::process(const Media &media)
{
    if (media.kind == Media::Kind::Audio && !media.samples.isEmpty()) {
        double sumOfSquares = 0;
        for (const float s : media.samples)
            sumOfSquares += static_cast<double>(s) * static_cast<double>(s);
        const double rms = std::sqrt(sumOfSquares / static_cast<double>(media.samples.size()));
        m_levelPermille = static_cast<int>(rms * 1000);
    }
    pass(media);
}

// AudioQueue

AudioQueue::AudioQueue(const SessionContext &context)
    : Stage(QStringLiteral("queue"), Placement::OwnThread, context)
{
}

void AudioQueue::start()
{
    QMetaObject::invokeMethod(
            this,
            [this] {
                m_timer = new QTimer(this);
                m_timer->setTimerType(Qt::PreciseTimer);
                m_timer->setInterval(5);
                connect(m_timer, &QTimer::timeout, this, &AudioQueue::release);
                m_timer->start();
            },
            Qt::BlockingQueuedConnection);
}

void AudioQueue::stop()
{
    QThread *home = QThread::currentThread();
    QMetaObject::invokeMethod(
            this,
            [this, home] {
                delete m_timer;
                m_timer = nullptr;
                m_buffers.clear();
                m_count = 0;
                moveToThread(home); // back to the supervisor, which deletes it
            },
            Qt::BlockingQueuedConnection);
}

void AudioQueue::process(const Media &media)
{
    // Sequence numbers wrap at 65536: extend them by the distance from the highest seen.
    qint64 extended = media.sequence;
    if (m_highest >= 0) {
        const auto distance = static_cast<qint16>(
                static_cast<quint16>(media.sequence - static_cast<quint16>(m_highest)));
        extended = m_highest + distance;
    }
    m_highest = std::max(m_highest, extended);
    if (extended <= m_released) {
        drop(); // too late: something after it has been played
        return;
    }
    m_buffers.insert(extended, media);
    if (m_buffers.size() > MaxQueued) {
        m_buffers.erase(m_buffers.begin());
        drop();
    }
    m_count = static_cast<int>(m_buffers.size());
}

void AudioQueue::release()
{
    const qint64 now = context().clock.now();
    while (!m_buffers.isEmpty()) {
        const auto first = m_buffers.begin();
        const qint64 due = first->pts + context().playoutDelay;
        if (due - Lead > now)
            break;
        if (due < now - 100000) {
            drop(); // more than 100 ms late: the device has played past it
            ++m_droppedLate;
            qCDebug(lcAudio) << "session" << context().id << "dropped a late buffer";
        } else {
            pass(*first);
        }
        m_released = first.key();
        m_buffers.erase(first);
    }
    m_count = static_cast<int>(m_buffers.size());
}

// AudioDevice

AudioDevice::AudioDevice(const SessionContext &context, QString threadName)
    : Stage(QStringLiteral("device"), Placement::PreviousThread, context),
      m_threadName(std::move(threadName))
{
}

AudioDevice::~AudioDevice()
{
    AudioDevice::stop();
}

void AudioDevice::start()
{
    m_thread = std::thread([this] { run(); });
}

void AudioDevice::stop()
{
    m_stopping = true;
    if (m_thread.joinable())
        m_thread.join();
    for (auto &slot : m_ring)
        delete slot.exchange(nullptr);
}

void AudioDevice::process(const Media &media)
{
    // The producer's end of the ring: one thread only, the stage before.
    const int at = m_write.load(std::memory_order_relaxed);
    if (m_ring.at(static_cast<std::size_t>(at)).load(std::memory_order_acquire) != nullptr) {
        drop(); // full
        return;
    }
    m_ring.at(static_cast<std::size_t>(at)).store(new Media(media), std::memory_order_release);
    m_write.store((at + 1) % RingSize, std::memory_order_relaxed);
}

void AudioDevice::run()
{
    nameThisThread(m_threadName);
    ThreadCount::enter();
    // Like a sound card's callback, this thread must never wait for anyone: it hands Sonde
    // its state in a snapshot each tick (design 0062), with how long a tick really took.
    Sonde::Snapshot state(m_threadName.toStdString(), "AudioDevice");
    constexpr auto Tick = std::chrono::milliseconds(10);
    auto next = std::chrono::steady_clock::now();
    auto previous = next;
    while (!m_stopping.load()) {
        next += Tick;
        std::this_thread::sleep_until(next);
        tick(std::chrono::duration_cast<std::chrono::microseconds>(Tick).count());
        const auto now = std::chrono::steady_clock::now();
        state.publish(
                { { "tickMs", std::chrono::duration<double, std::milli>(now - previous).count() },
                  { "playedMs", static_cast<long long>(playedMs()) },
                  { "underruns", static_cast<long long>(underruns()) },
                  { "lateMs", lateMs() },
                  { "level", level() } });
        previous = now;
    }
    delete m_current;
    m_current = nullptr;
    ThreadCount::leave();
}

void AudioDevice::tick(qint64 us)
{
    qint64 remaining = us;
    bool waiting = false;
    double sumOfSquares = 0;
    qint64 count = 0;
    while (remaining > 0) {
        if (m_current == nullptr) {
            const int at = m_read.load(std::memory_order_relaxed);
            auto &slot = m_ring.at(static_cast<std::size_t>(at));
            Media *next = slot.load(std::memory_order_acquire);
            if (next == nullptr)
                break; // nothing to play: an underrun, once playing
            const qint64 due = next->pts + context().playoutDelay;
            if (due > context().clock.now() + (us - remaining) + us / 2) {
                waiting = true; // not yet due: silence until it is
                break;
            }
            slot.store(nullptr, std::memory_order_release);
            m_read.store((at + 1) % RingSize, std::memory_order_relaxed);
            m_current = next;
            m_position = 0;
            consumed();
            if (m_lastPts >= 0 && next->pts < m_lastPts)
                ++m_misordered;
            m_lastPts = next->pts;
        }
        const qint64 rate = std::max(1, m_current->sampleRate);
        const qint64 wanted = std::max<qint64>(1, (remaining * rate + 999999) / 1000000);
        const qint64 take = std::min<qint64>(wanted, m_current->samples.size() - m_position);
        for (qint64 i = 0; i < take; ++i) {
            const float s = m_current->samples.at(m_position + i);
            sumOfSquares += static_cast<double>(s) * static_cast<double>(s);
        }
        count += take;
        m_position += take;
        const qint64 played = take * 1000000 / rate;
        m_playedUs += played;
        remaining -= played;
        const qint64 samplePts = m_current->pts + m_position * 1000000 / rate;
        m_lateUs = context().clock.now() - (samplePts + context().playoutDelay);
        if (m_position >= m_current->samples.size()) {
            delete m_current;
            m_current = nullptr;
        }
        if (take == 0)
            break;
    }
    if (count > 0)
        m_started = true;
    if (remaining > 0 && m_started && !waiting)
        ++m_underruns;
    const double rms = count > 0 ? std::sqrt(sumOfSquares / static_cast<double>(count)) : 0.0;
    m_level = static_cast<int>(rms * 1000);
}

// VideoBuffer

VideoBuffer::VideoBuffer(const SessionContext &context)
    : Stage(QStringLiteral("buffer"), Placement::OwnThread, context)
{
}

void VideoBuffer::start()
{
    QMetaObject::invokeMethod(
            this,
            [this] {
                m_timer = new QTimer(this);
                m_timer->setTimerType(Qt::PreciseTimer);
                m_timer->setInterval(4);
                connect(m_timer, &QTimer::timeout, this, &VideoBuffer::release);
                m_timer->start();
            },
            Qt::BlockingQueuedConnection);
}

void VideoBuffer::stop()
{
    QThread *home = QThread::currentThread();
    QMetaObject::invokeMethod(
            this,
            [this, home] {
                delete m_timer;
                m_timer = nullptr;
                m_frames.clear();
                m_count = 0;
                moveToThread(home);
            },
            Qt::BlockingQueuedConnection);
}

void VideoBuffer::process(const Media &media)
{
    if (media.pts + context().playoutDelay < context().clock.now() - 50000) {
        drop(); // too late to show
        qCDebug(lcVideo) << "session" << context().id << "dropped a late frame";
        return;
    }
    m_frames.insert(media.pts, media);
    if (m_frames.size() > MaxBuffered) {
        m_frames.erase(m_frames.begin());
        drop();
        qCDebug(lcVideo) << "session" << context().id << "buffer full: dropped the oldest frame";
    }
    m_count = static_cast<int>(m_frames.size());
}

void VideoBuffer::release()
{
    const qint64 now = context().clock.now();
    while (!m_frames.isEmpty()) {
        const auto first = m_frames.begin();
        if (first.key() + context().playoutDelay - Lead > now)
            break;
        if (first.key() <= m_lastPts) {
            drop(); // a later frame was already shown
        } else {
            m_lastPts = first.key();
            pass(*first);
        }
        m_frames.erase(first);
    }
    m_count = static_cast<int>(m_frames.size());
}

// Renderer

Renderer::Renderer(const SessionContext &context)
    : Stage(QStringLiteral("render"), Placement::Gui, context)
{
}

void Renderer::process(const Media &media)
{
    m_frame = media.frame;
    m_lateUs = context().clock.now() - (media.pts + context().playoutDelay);
    consumed();
    Q_EMIT frameChanged();
}

} // namespace Player
