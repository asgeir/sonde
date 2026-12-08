#pragma once

/// @file trace_p.h
/// @brief Private: the session trace, `SONDE_TRACE` (design 0056).

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QString>

#include <memory>

namespace Sonde::Detail {

/// @brief Writes every request a server receives and every reply it sends, one JSON line
///        each, with the images in replies saved beside the file (design 0056).
///
/// For a walkthrough or a demonstration: what the agent asked and what it was told, from
/// whatever client and transport. Thread-safe: replies may come from any thread.
class Trace
{
public:
    /// @brief The trace `SONDE_TRACE` asks for, or nullptr if it is unset or can't be written.
    static std::unique_ptr<Trace> fromEnvironment();

    /// @brief A trace into @p path, with images in "<path without .jsonl>-images/".
    ///
    /// An existing trace is appended to, after a "start" line with the process id and the
    /// time, and image numbers go on from the highest in the folder.
    /// @return The trace, or nullptr if @p path can't be written.
    static std::unique_ptr<Trace> open(const QString &path);

    /// @brief Writes a request (or a notification) @p message from session @p session.
    void request(const QString &session, const QJsonObject &message);
    /// @brief Writes the reply @p message to session @p session; images in it are saved as
    ///        files, and the line names the file instead of the data.
    void reply(const QString &session, const QJsonObject &message);

private:
    /// @brief A trace writing @p file, its images into @p images.
    Trace(std::unique_ptr<QFile> file, QString images);
    /// @brief Writes one line: @p kind ("start", "request" or "reply"), @p session and
    ///        @p message.
    void write(const QString &kind, const QString &session, const QJsonObject &message);
    /// @brief @p message with each image's data saved to a file and replaced by its name.
    QJsonObject withImagesSaved(QJsonObject message);

    QMutex m_mutex; ///< One line at a time.
    std::unique_ptr<QFile> m_file; ///< The trace.
    QString m_images; ///< Where images go.
    QString m_imagesName; ///< That folder's name, as lines give it.
    QElapsedTimer m_clock; ///< Milliseconds since this process opened the trace.
    int m_imageCount = 0; ///< Images saved so far.
};

} // namespace Sonde::Detail
