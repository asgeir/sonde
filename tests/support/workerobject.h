#pragma once

/// @file workerobject.h
/// @brief An object for tests of objects on worker threads (design 0059): its property and
///        method note which thread they ran on.

#include <QtCore/QObject>
#include <QtCore/QThread>

#include <atomic>

namespace SondeTest {

/// @brief Lives on a worker thread in the tests. Reading or writing `count`, or calling
///        bump(), notes the thread it happened on.
class WorkerObject : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int count READ count WRITE setCount NOTIFY counted)

public:
    /// @brief Named @p name, with no parent.
    explicit WorkerObject(const QString &name) { setObjectName(name); }

    /// @brief The count; notes the reading thread.
    int count() const
    {
        lastThread = QThread::currentThread();
        return m_count;
    }
    /// @brief Sets the count; notes the writing thread.
    void setCount(int count)
    {
        lastThread = QThread::currentThread();
        m_count = count;
        Q_EMIT counted(m_count);
    }
    /// @brief Adds @p by to the count and returns it; notes the calling thread.
    Q_INVOKABLE int bump(int by)
    {
        setCount(m_count + by);
        return m_count;
    }

    /// @brief @p length x's; notes the calling thread (design 0195).
    Q_INVOKABLE QString repeated(int length)
    {
        lastThread = QThread::currentThread();
        return { length, QLatin1Char('x') };
    }

    /// @brief The thread of the last read, write or call.
    mutable std::atomic<QThread *> lastThread = nullptr;

Q_SIGNALS:
    /// @brief The count changed.
    void counted(int count);

private:
    int m_count = 0; ///< The count.
};

} // namespace SondeTest
