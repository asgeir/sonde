/// @file pipeline.cpp
/// @brief Pipeline descriptions, and running pipelines.

#include "pipeline.h"

#include "network.h"
#include "stages.h"

#include <QtCore/QRegularExpression>

#include <algorithm>
#include <array>

namespace Player {

namespace {

/// @brief Which media a stage takes.
enum class Takes { Packets, Decoded, Anything };

/// @brief What a description may say about a stage.
struct StageInfo
{
    const char *name; ///< Its name.
    int args; ///< Its arguments: 0 or 1, or -1 for one or more words.
    bool audio; ///< In audio pipelines.
    bool video; ///< In video pipelines.
    Takes takes; ///< What it takes.
    bool insertable; ///< Whether it can be inserted into a running pipeline.
};

/// @brief Every stage a description may name.
constexpr std::array<StageInfo, 12> Known = { {
        { "depacketize", 0, true, true, Takes::Packets, false },
        { "decode", 0, true, true, Takes::Packets, false },
        { "resample", 1, true, false, Takes::Decoded, true },
        { "gain", 1, true, false, Takes::Decoded, true },
        { "deinterlace", 0, false, true, Takes::Decoded, true },
        { "scale", 1, false, true, Takes::Decoded, true },
        { "overlay", -1, false, true, Takes::Decoded, true },
        { "tap", 0, true, true, Takes::Anything, true },
        { "queue", 0, true, false, Takes::Decoded, false },
        { "device", 0, true, false, Takes::Decoded, false },
        { "buffer", 0, false, true, Takes::Decoded, false },
        { "render", 0, false, true, Takes::Decoded, false },
} };

/// @brief What the description may say about @p name, or nullptr if it is no stage.
const StageInfo *info(const QString &name)
{
    // A loop, not std::find_if: the iterator is a pointer in some libraries and not others.
    for (const StageInfo &i : Known) {
        if (name == QLatin1String(i.name))
            return &i;
    }
    return nullptr;
}

/// @brief @p text as a size, such as "640x360".
std::optional<QSize> sizeOf(const QString &text)
{
    static const QRegularExpression pattern(QStringLiteral("^(\\d+)x(\\d+)$"));
    const QRegularExpressionMatch m = pattern.match(text);
    if (!m.hasMatch())
        return std::nullopt;
    const QSize size(m.captured(1).toInt(), m.captured(2).toInt());
    if (size.width() < 16 || size.height() < 16 || size.width() > 4096 || size.height() > 4096)
        return std::nullopt;
    return size;
}

/// @brief An error message if @p spec's arguments are wrong, or empty.
QString checkArguments(const StageSpec &spec)
{
    if (spec.name == QLatin1String("resample")) {
        bool ok = false;
        const int rate = spec.args.value(0).toInt(&ok);
        if (!ok || rate < 8000 || rate > 192000)
            return QStringLiteral("resample takes a rate from 8000 to 192000, such as 48000");
    } else if (spec.name == QLatin1String("gain")) {
        bool ok = false;
        const double db = spec.args.value(0).toDouble(&ok);
        if (!ok || db < -60 || db > 20)
            return QStringLiteral("gain takes decibels from -60 to 20, such as -6");
    } else if (spec.name == QLatin1String("scale")) {
        if (!sizeOf(spec.args.value(0)))
            return QStringLiteral("scale takes a size, such as 640x360");
    }
    return { };
}

} // namespace

// StageSpec and PipelineSpec

QString StageSpec::text() const
{
    return (QStringList{ name } + args).join(QLatin1Char(' '));
}

QString PipelineSpec::text() const
{
    QStringList parts;
    for (const StageSpec &s : stages)
        parts << s.text();
    return (audio ? QStringLiteral("audio: ") : QStringLiteral("video: "))
            + parts.join(QStringLiteral(" ! "));
}

std::optional<StageSpec> PipelineSpec::parseStage(const QString &text, QString *error)
{
    QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        *error = QStringLiteral("an empty stage");
        return std::nullopt;
    }
    StageSpec spec;
    spec.name = words.takeFirst();
    const StageInfo *i = info(spec.name);
    if (i == nullptr) {
        *error = QStringLiteral("no stage is called \"%1\"").arg(spec.name);
        return std::nullopt;
    }
    if (i->args == -1 && !words.isEmpty()) {
        spec.args = QStringList{ words.join(QLatin1Char(' ')) };
    } else {
        spec.args = words;
    }
    if ((i->args == -1 && spec.args.isEmpty()) || (i->args >= 0 && spec.args.size() != i->args)) {
        QString takes = QStringLiteral("some text");
        if (i->args == 0) {
            takes = QStringLiteral("no arguments");
        } else if (i->args == 1) {
            takes = QStringLiteral("one argument");
        }
        *error = QStringLiteral("%1 takes %2").arg(spec.name, takes);
        return std::nullopt;
    }
    *error = checkArguments(spec);
    if (!error->isEmpty())
        return std::nullopt;
    return spec;
}

std::optional<PipelineSpec> PipelineSpec::parse(const QString &text, QString *error)
{
    const qsizetype colon = text.indexOf(QLatin1Char(':'));
    const QString kind = text.left(colon).trimmed();
    if (colon < 0 || (kind != QLatin1String("audio") && kind != QLatin1String("video"))) {
        *error = QStringLiteral("a description starts \"audio:\" or \"video:\"");
        return std::nullopt;
    }
    PipelineSpec spec;
    spec.audio = kind == QLatin1String("audio");
    for (const QString &part : text.mid(colon + 1).split(QLatin1Char('!'))) {
        const std::optional<StageSpec> stage = parseStage(part.trimmed(), error);
        if (!stage)
            return std::nullopt;
        spec.stages << *stage;
    }
    *error = spec.check();
    if (!error->isEmpty())
        return std::nullopt;
    return spec;
}

QString PipelineSpec::check() const
{
    const QString kind = audio ? QStringLiteral("audio") : QStringLiteral("video");
    const QString sink = audio ? QStringLiteral("device") : QStringLiteral("render");
    const QString holder = audio ? QStringLiteral("queue") : QStringLiteral("buffer");
    const auto count = [this](const QString &name) {
        return std::count_if(stages.begin(), stages.end(),
                             [&name](const StageSpec &s) { return s.name == name; });
    };
    const auto position = [this](const QString &name) {
        return std::find_if(stages.begin(), stages.end(),
                            [&name](const StageSpec &s) { return s.name == name; })
                - stages.begin();
    };
    for (const StageSpec &s : stages) {
        const StageInfo *i = info(s.name);
        if (i == nullptr || !(audio ? i->audio : i->video))
            return QStringLiteral("%1 is not a stage of %2 pipelines").arg(s.name, kind);
    }
    for (const QString &needed :
         { QStringLiteral("depacketize"), QStringLiteral("decode"), holder, sink }) {
        if (count(needed) != 1) {
            return QStringLiteral("a%1 %2 pipeline has one %3")
                    .arg(audio ? QStringLiteral("n") : QString(), kind, needed);
        }
    }
    if (stages.constLast().name != sink)
        return QStringLiteral("%1 must be the last stage").arg(sink);
    if (position(QStringLiteral("depacketize")) > position(QStringLiteral("decode")))
        return QStringLiteral("depacketize must come before decode");
    if (position(QStringLiteral("decode")) > position(holder))
        return QStringLiteral("decode must come before %1").arg(holder);
    const auto decoded = position(QStringLiteral("decode"));
    for (qsizetype n = 0; n < stages.size(); ++n) {
        const StageInfo *i = info(stages.at(n).name);
        if (i->takes == Takes::Decoded && n < decoded) {
            return QStringLiteral("%1 takes decoded %2, so it must come after decode")
                    .arg(stages.at(n).name, kind);
        }
    }
    return { };
}

// Pipeline

Pipeline::Pipeline(const SessionContext &context, const PipelineSpec &spec, NetworkSession *source,
                   QObject *parent)
    : QObject(parent), m_context(context), m_spec(spec), m_source(source)
{
    setObjectName(QStringLiteral("s%1.%2")
                          .arg(context.id)
                          .arg(spec.audio ? QStringLiteral("audio") : QStringLiteral("video")));
    for (qsizetype n = 0; n < spec.stages.size(); ++n) {
        Stage *stage = make(spec.stages.at(n), static_cast<int>(n));
        place(stage);
        m_stages << stage;
    }
    // From the sink back to the source, so that nothing flows into a stage not yet linked.
    m_links.resize(m_stages.size());
    for (qsizetype n = m_stages.size() - 1; n >= 0; --n)
        m_links.replace(n, link(n == 0 ? nullptr : m_stages.at(n - 1), m_stages.at(n)));
}

Pipeline::~Pipeline()
{
    stop();
}

Stage *Pipeline::find(const QString &kind) const
{
    const auto found = std::find_if(m_stages.begin(), m_stages.end(),
                                    [&kind](const Stage *s) { return s->kind() == kind; });
    return found == m_stages.end() ? nullptr : *found;
}

Stage *Pipeline::make(const StageSpec &spec, int index)
{
    const QString line = m_spec.audio ? QStringLiteral("audio") : QStringLiteral("video");
    const QString threadName = QStringLiteral("s%1-%2-%3").arg(m_context.id).arg(line, spec.name);
    Stage *stage = nullptr;
    const QString &n = spec.name;
    if (n == QLatin1String("depacketize")) {
        stage = new Depacketizer(m_context);
    } else if (n == QLatin1String("decode")) {
        stage = new Decoder(m_context, threadName);
    } else if (n == QLatin1String("resample")) {
        stage = new Resampler(m_context, spec.args.at(0).toInt());
    } else if (n == QLatin1String("gain")) {
        stage = new Gain(m_context, spec.args.at(0).toDouble());
    } else if (n == QLatin1String("deinterlace")) {
        stage = new Deinterlacer(m_context);
    } else if (n == QLatin1String("scale")) {
        stage = new Scaler(m_context, sizeOf(spec.args.at(0)).value_or(QSize(640, 360)));
    } else if (n == QLatin1String("overlay")) {
        stage = new Overlay(m_context, spec.args.at(0));
    } else if (n == QLatin1String("tap")) {
        stage = new Tap(m_context);
    } else if (n == QLatin1String("queue")) {
        stage = new AudioQueue(m_context);
    } else if (n == QLatin1String("device")) {
        stage = new AudioDevice(m_context, threadName);
    } else if (n == QLatin1String("buffer")) {
        stage = new VideoBuffer(m_context);
    } else {
        stage = new Renderer(m_context);
    }
    stage->setObjectName(
            QStringLiteral("s%1.%2.%3.%4").arg(m_context.id).arg(line).arg(index).arg(n));
    // A key-frame request goes back to the network session, on its thread.
    connect(stage, &Stage::keyFrameNeeded, m_source, &NetworkSession::requestKeyFrame);
    return stage;
}

void Pipeline::place(Stage *stage)
{
    if (stage->placement() == Stage::Placement::OwnThread) {
        const QString line = m_spec.audio ? QStringLiteral("audio") : QStringLiteral("video");
        auto *thread = new EventLoopThread(
                QStringLiteral("s%1-%2-%3").arg(m_context.id).arg(line, stage->kind()));
        stage->moveToThread(thread);
        thread->start();
        m_threads << thread;
        m_threadOf.insert(stage, thread);
    }
    stage->start();
}

QMetaObject::Connection Pipeline::link(Stage *from, Stage *to)
{
    // A stage on the previous stage's thread is called directly, as are the stages whose
    // input() only hands the item on (a decoder's queue, a pool's tasks). The others are
    // called on their own thread, through its event loop.
    const Qt::ConnectionType type = to->placement() == Stage::Placement::OwnThread
                    || to->placement() == Stage::Placement::Gui
            ? Qt::QueuedConnection
            : Qt::DirectConnection;
    if (from == nullptr) {
        return connect(m_source,
                       m_spec.audio ? &NetworkSession::audioPacket : &NetworkSession::videoPacket,
                       to, &Stage::input, type);
    }
    return connect(from, &Stage::output, to, &Stage::input, type);
}

QString Pipeline::insert(int index, const StageSpec &stage)
{
    if (m_stopped)
        return QStringLiteral("the session has closed");
    if (index < 0 || index >= m_stages.size()) {
        return QStringLiteral("a stage can be inserted before stages 0 to %1")
                .arg(m_stages.size() - 1);
    }
    const StageInfo *i = info(stage.name);
    if (i == nullptr || !i->insertable) {
        return QStringLiteral("%1 can't be inserted into a running pipeline; resample, gain, "
                              "deinterlace, scale, overlay and tap can")
                .arg(stage.name);
    }
    PipelineSpec next = m_spec;
    next.stages.insert(index, stage);
    QString error = next.check();
    if (!error.isEmpty())
        return error;

    Stage *added = make(stage, index);
    place(added);
    Stage *after = m_stages.at(index);
    Stage *before = index == 0 ? nullptr : m_stages.at(index - 1);
    // New stage to the next one first, then the old link cut, then the stage before to the
    // new one: an item in flight may be lost, but none goes through twice.
    const QMetaObject::Connection out = link(added, after);
    disconnect(m_links.at(index));
    const QMetaObject::Connection in = link(before, added);
    m_links.replace(index, out);
    m_links.insert(index, in);
    m_stages.insert(index, added);
    m_spec = next;
    qCInfo(lcSupervisor) << "session" << m_context.id << "inserted" << stage.text() << "at" << index
                         << "of" << m_spec.text();
    Q_EMIT changed();
    return { };
}

void Pipeline::stop()
{
    if (m_stopped)
        return;
    m_stopped = true;
    for (const QMetaObject::Connection &c : std::as_const(m_links))
        disconnect(c);
    // In order from the network: a stage stops once nothing before it can call it.
    for (Stage *stage : std::as_const(m_stages)) {
        stage->stop();
        if (QThread *thread = m_threadOf.value(stage)) {
            thread->quit();
            thread->wait();
        }
    }
    qDeleteAll(m_stages);
    m_stages.clear();
    qDeleteAll(m_threads);
    m_threads.clear();
    m_threadOf.clear();
}

} // namespace Player
