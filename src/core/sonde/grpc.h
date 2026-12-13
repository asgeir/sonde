#pragma once

/// @file grpc.h
/// @brief A thread port for a gRPC completion queue's loop (design 0068): Sonde wakes the
///        loop through the queue itself, with a grpc::Alarm. Header-only: the application
///        links gRPC, and Sonde doesn't. Needs gRPC 1.51 or later.

#include <sonde/threadport.h>

#include <grpc/support/time.h>
#include <grpcpp/alarm.h>
#include <grpcpp/completion_queue.h>

#include <atomic>
#include <cassert>
#include <string>
#include <utility>

namespace Sonde {

/// @brief A ThreadPort (design 0062) for a thread that waits in a gRPC completion queue's
///        Next(): Sonde wakes it with an alarm on the queue, due at once, and the loop
///        pumps the port when the alarm's tag comes out.
///
/// Make it on the loop's thread, and give the loop handles():
/// @code
/// Sonde::CompletionQueuePort port("cq-0", *cq);
/// port.addObject({ "Orders", "orders", [this] { return values(); } });
///
/// void *tag = nullptr;
/// bool ok = false;
/// while (cq->Next(&tag, &ok)) {
///     if (port.handles(tag))   // Sonde's wake: the port has pumped, here
///         continue;
///     static_cast<Call *>(tag)->proceed(ok);
/// }
/// @endcode
///
/// A burst of requests sets one alarm: until its tag has come out, a wake sets none. One
/// port per queue and thread, each with a name of its own. A loop that waits in AsyncNext()
/// with a deadline doesn't need this class: a plain ThreadPort, pumped each time round,
/// answers within the deadline.
///
/// **Shutting down,** the order matters, as for any tag on the queue: stop() before the
/// queue's Shutdown(), since an alarm set on a queue that is shutting down is an error in
/// gRPC; then drain the queue with Next(), still passing each tag to handles(), since an
/// alarm already set still comes out; and only then destroy the port.
class CompletionQueuePort
{
public:
    /// @brief A port for the calling thread, called @p name in the object tree, woken
    ///        through @p queue. The queue must outlive the port.
    CompletionQueuePort(std::string name, grpc::CompletionQueue &queue)
        : m_queue(queue), m_port(std::move(name))
    {
        m_port.setWake([this] { wake(); });
        // A request that came in before the wake was set (thread_freeze on the new port,
        // say) set no alarm: run it now, on this thread, since nothing would wake it.
        m_port.pump();
    }

    /// @brief Ends the port: stop(), then the ThreadPort's end. Call it once the queue
    ///        has been drained, so that no tag of this port is still on it.
    ~CompletionQueuePort()
    {
        stop();
        // An alarm still set would come out of the queue after the port, as a tag nothing
        // recognises: see "Shutting down" above.
        assert(!m_set.load(std::memory_order_acquire));
    }

    CompletionQueuePort(const CompletionQueuePort &) = delete;
    CompletionQueuePort &operator=(const CompletionQueuePort &) = delete;

    /// @brief Shows @p object, until removeObject() or the port's end
    ///        (ThreadPort::addObject()). @return Its id.
    PortObjectId addObject(PortObject object) { return m_port.addObject(std::move(object)); }
    /// @brief Stops showing object @p id (ThreadPort::removeObject()).
    void removeObject(PortObjectId id) { m_port.removeObject(id); }

    /// @brief Whether @p tag is this port's alarm. If it is, runs the requests that have
    ///        come in, on this thread, before returning true. Call it from the loop's
    ///        thread with every tag that comes out of the queue.
    bool handles(const void *tag)
    {
        if (tag != alarmTag())
            return false;
        // Before pumping: a request that comes in while the port pumps sets the next alarm.
        // An exchange, not a store: a wake that found the alarm still set is then ordered
        // before the pump, which sees its request. With a store, the pump's read of the
        // queue may come first, and that request would wait for another one's wake.
        m_set.exchange(false, std::memory_order_acq_rel);
        m_port.pump();
        return true;
    }

    /// @brief Runs the requests that have come in, on this thread, without waiting for the
    ///        alarm: for a loop that also wakes for reasons of its own.
    void pump() { m_port.pump(); }

    /// @brief Sets no more alarms: call it before the queue's Shutdown(). Requests that
    ///        come in after it wait for a pump, or fail when the port ends. Waits for a
    ///        wake Sonde is making just then, so don't call it while holding a lock that
    ///        Sonde's own threads take.
    void stop() { m_port.setWake({ }); }

private:
    /// @brief The tag that the alarm puts on the queue: an address only this port has.
    void *alarmTag() { return &m_alarm; }

    /// @brief Sonde's wake, on one of Sonde's threads: sets the alarm, unless it is set.
    void wake()
    {
        if (!m_set.exchange(true, std::memory_order_acq_rel))
            m_alarm.Set(&m_queue, gpr_now(GPR_CLOCK_MONOTONIC), alarmTag());
    }

    grpc::CompletionQueue &m_queue; ///< The queue the loop waits in.
    grpc::Alarm m_alarm; ///< Puts the wake on the queue.
    std::atomic<bool> m_set{ false }; ///< Whether the alarm is set and its tag not yet out.
    ThreadPort m_port; ///< Last, so it ends first: no wake runs once the alarm is gone.
};

} // namespace Sonde
