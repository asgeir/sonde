#pragma once

/// @file eventstack_p.h
/// @brief Private: the code behind an event (design 0150): the call stack that a focus change,
///        a watched signal's emission or a window's coming and going (design 0151) happened in,
///        and the function of the application's in it.

#include "stackcapture_p.h"

#include <sonde/eventsource.h>
#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <atomic>
#include <memory>
#include <optional>

#if defined(Q_CC_MSVC) && !defined(Q_CC_CLANG)
#  include <intrin.h>
/// @brief Where the function this is used in returns to: what EventStack::take() starts from.
#  define SONDE_RETURN_ADDRESS() _ReturnAddress()
#else
/// @brief Where the function this is used in returns to: what EventStack::take() starts from.
#  define SONDE_RETURN_ADDRESS() __builtin_return_address(0)
#endif

namespace Sonde::Detail {

struct NamedStack;

/// @brief An event's stack, named, as the event buffer keeps it. Stacks of the same place
///        share their frames.
class EventCallStack
{
public:
    /// @brief The stack whose C++ frames are @p stack's, with QML's frames @p script, and the
    ///        event handler @p handler known to be running, called from frame @p handlerFrame.
    EventCallStack(std::shared_ptr<const NamedStack> stack, QJsonArray script, QString handler,
                   int handlerFrame);

    /// @brief `by`, for the event's data: the application's function nearest the top, or empty.
    QJsonObject by() const;
    /// @brief The same in a few words, for the event's message: "MainWindow::save() (myapp)".
    QString byText() const;
    /// @brief `through`, for the event's data: the function of Qt's that decided to, if none of
    ///        the application's did; or empty (design 0151).
    QJsonObject through() const;
    /// @brief The same in a few words: "QMenu::keyPressEvent()".
    QString throughText() const;
    /// @brief Whether the object was being destroyed.
    SONDE_CORE_EXPORT bool destroying() const;
    /// @brief @p event with the whole stack: in its data as `samples` and `modules`, as a
    ///        stall has them, and in its message as text. Qt's and Sonde's frames are folded
    ///        unless @p full, and the first folded line says how to see them (design 0196).
    Event addedTo(Event event, bool full = false) const;

private:
    /// @brief The whole stack, top first, QML's frames where QML called; not folded.
    QJsonArray frames() const;
    /// @brief Whether the frame of QML's nearest the top is nearer than the C++ code's.
    bool causedByScript() const;

    std::shared_ptr<const NamedStack> m_stack; ///< The C++ frames.
    QJsonArray m_script; ///< QML's: "name", "file", "line" and "qml".
    QString m_handler; ///< The event handler that was running: "QMenu::mouseReleaseEvent()".
    int m_handlerFrame = -1; ///< Index of its delivery among the raw addresses; -1: none known.
};

/// @brief The stack of the calling thread at the moment of an event, not named yet: taking it
///        costs microseconds, naming it for the first time some hundred.
class SONDE_CORE_EXPORT EventStack
{
public:
    /// @brief The calling thread's stack, from the caller at return address @p below on (see
    ///        SONDE_RETURN_ADDRESS()), or std::nullopt if the platform can't take one. Only
    ///        for a source whose events get stacks (stacksWanted()).
    /// @param object What the event is about: its QML engine is the first one asked for QML's
    ///        own stack.
    /// @param signal The name of the signal, for an emission.
    /// @param classes The classes of @p object, if it may be being deleted: their destructors
    ///        aren't the cause.
    static std::optional<EventStack> take(const void *below, const QObject *object,
                                          const QString &signal = { },
                                          const QStringList &classes = { });

    /// @brief Says that this happened in @p handler, an event handler, if @p delivery is still
    ///        going on: the stack taken by an event filter before Qt called the handler. It is
    ///        what decided, where the compiler made its last call a jump and the stack doesn't
    ///        have it (design 0151).
    void setHandler(const EventStack &delivery, const QString &handler);

    /// @brief Names the frames. Any thread, and soon: a module unloaded since can't be named.
    std::shared_ptr<const EventCallStack> named() const;

private:
    RawStack m_raw; ///< The return addresses.
    QJsonArray m_script; ///< QML's own stack.
    QString m_signal; ///< As take() has it.
    QStringList m_classes; ///< As take() has them.
    QString m_handler; ///< As setHandler() has it.
    int m_handlerFrame = -1; ///< Where its delivery is in m_raw, or -1.
};

/// @brief How many stacks have been named in this process, for the tests: one kept from
///        before isn't named again.
SONDE_CORE_EXPORT quint64 stacksNamedForTest();

/// @brief Whether an event that the application's code didn't cause names Qt's function.
enum class QtsFunction {
    Unnamed, ///< It says nothing (design 0150).
    Named, ///< It ends with "; through ..." (design 0151).
};

/// @brief Emits an event from @p source, as EventSource::emitEvent() does, with @p stack: its
///        message and data say what caused it, and the event buffer keeps the whole stack.
SONDE_CORE_EXPORT void emitWithStack(EventSource *source, LogLevel level, const QString &message,
                                     const QString &category, QJsonObject data,
                                     const std::optional<EventStack> &stack,
                                     QtsFunction qts = QtsFunction::Unnamed);

/// @brief The stack of @p event, if this thread is emitting it with emitWithStack(), or null.
std::shared_ptr<const EventCallStack> stackBeingEmitted(const Event &event);

/// @brief The data properties an event with a stack may have, for its source's schema.
SONDE_CORE_EXPORT QJsonObject eventStackProperties();
/// @brief The data property `through`, for the sources whose events have it.
SONDE_CORE_EXPORT QJsonObject throughProperty();

/// @brief Whether @p source's events get stacks (design 0150, D2): off when the application or
///        the user turned stack samples off, or the source has no server. It outlives the
///        source, for what emits on other threads.
SONDE_CORE_EXPORT std::shared_ptr<const std::atomic<bool>> stacksWanted(const EventSource *source);
/// @brief Sets what stacksWanted() gives.
void setStacksWanted(EventSource *source, bool on);

/// @brief QML's own stack on this thread, for Sonde::Quick to give, as Sonde::Core doesn't
///        link QtQml.
struct ScriptStacks
{
    /// @brief The calling thread's QML functions, top first, each with "name", "file" and
    ///        "line"; empty if no engine is running any. The object is as take() has it.
    using Provider = QJsonArray (*)(const QObject *object);
    Provider provider = nullptr; ///< Gives the stack.
    ModuleRange qml; ///< QtQml, which is on the C++ stack whenever QML is running.
};
/// @brief Sets where QML's stacks come from. Call it on the main thread, before events.
SONDE_CORE_EXPORT void setScriptStacks(const ScriptStacks &stacks);

} // namespace Sonde::Detail
