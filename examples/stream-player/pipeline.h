#pragma once

/// @file pipeline.h
/// @brief Pipeline descriptions, and a session's running pipeline (design 0057).

#include "media.h"

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>

namespace Player {

class NetworkSession;
class Stage;

/// @brief One stage in a description: its name and arguments, as in "resample 48000".
struct StageSpec
{
    QString name; ///< Such as "resample".
    QStringList args; ///< Such as {"48000"}.

    /// @brief As written in a description.
    QString text() const;
};

/// @brief A pipeline description, in the manner of gst-launch:
///        "video: depacketize ! decode ! deinterlace ! buffer ! render".
struct PipelineSpec
{
    bool audio = true; ///< An audio pipeline, or video.
    QList<StageSpec> stages; ///< In order, from the network to the sink.

    /// @brief As written.
    QString text() const;
    /// @brief An error message if the stages don't make a working pipeline, or empty.
    QString check() const;
    /// @brief The description @p text, or nothing with @p error set.
    static std::optional<PipelineSpec> parse(const QString &text, QString *error);
    /// @brief One stage, @p text, such as "gain -6", or nothing with @p error set.
    static std::optional<StageSpec> parseStage(const QString &text, QString *error);
};

/// @brief A session's audio or video pipeline, running: its stages, and the threads it
///        started for them. Lives on the supervisor's thread.
class Pipeline : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString description READ description NOTIFY changed)

public:
    /// @brief Builds @p spec for session @p context, fed by @p source, and starts it.
    Pipeline(const SessionContext &context, const PipelineSpec &spec, NetworkSession *source,
             QObject *parent = nullptr);
    ~Pipeline() override;

    /// @brief The description, with any inserted stages.
    QString description() const { return m_spec.text(); }
    /// @brief The stages, in order.
    const QList<Stage *> &stages() const { return m_stages; }
    /// @brief The first stage of kind @p kind, or nullptr.
    Stage *find(const QString &kind) const;

    /// @brief Inserts @p stage before the stage at @p index, while the pipeline runs.
    /// @return An error message, or empty.
    QString insert(int index, const StageSpec &stage);

    /// @brief Stops every stage and thread, in order from the network. The source must have
    ///        stopped first, so that nothing is being delivered while it runs.
    void stop();

Q_SIGNALS:
    /// @brief A stage was inserted.
    void changed();

private:
    /// @brief A new stage for @p spec at position @p index (for its name).
    Stage *make(const StageSpec &spec, int index);
    /// @brief Puts @p stage on its thread, and starts it.
    void place(Stage *stage);
    /// @brief Connects @p from (the source if nullptr) to @p to.
    QMetaObject::Connection link(Stage *from, Stage *to);

    SessionContext m_context; ///< The session.
    PipelineSpec m_spec; ///< What runs.
    NetworkSession *m_source; ///< Where packets come from.
    QList<Stage *> m_stages; ///< In order.
    QList<QMetaObject::Connection> m_links; ///< m_links[i] feeds m_stages[i].
    QList<QThread *> m_threads; ///< The event-loop threads started for stages.
    QHash<Stage *, QThread *> m_threadOf; ///< Each own-thread stage's thread.
    bool m_stopped = false; ///< stop() was called.
};

} // namespace Player
