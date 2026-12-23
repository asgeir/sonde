#pragma once

/// @file visibility_p.h
/// @brief Private: watching which widgets and windows are shown, hidden and deleted (design
///        0151), between signal_watch, which is here, and the `windows` source, which hears of
///        them, in Sonde::Gui.

#include "eventstack_p.h"

#include <sonde/sonde_core_export.h>

#include <QtCore/QObject>
#include <QtCore/QString>

#include <functional>
#include <optional>

namespace Sonde::Detail {

/// @brief A widget or window that was shown, hidden or deleted.
struct VisibilityChange
{
    /// @brief What happened to it.
    enum class What {
        Shown, ///< It was shown.
        Hidden, ///< It was hidden or closed.
        Deleted, ///< It was deleted while visible.
    };
    What what = What::Shown; ///< What happened.
    QString object; ///< Its id.
    QString description; ///< It, in a few words: "@0x... QMenu#contextMenu".
    bool parentHidden = false; ///< Something it is in is hidden: nothing changed on the screen.
    bool later = false; ///< Deleted from the event loop, after deleteLater().
    std::optional<EventStack> stack; ///< The code behind it.
};

/// @brief "shown", "hidden" or "deleted".
SONDE_CORE_EXPORT QString visibilityWord(VisibilityChange::What what);

/// @brief @p change in a sentence, less the code behind it: "@0x... QMenu#contextMenu hidden".
SONDE_CORE_EXPORT QString visibilityText(const VisibilityChange &change);

/// @brief Tells signal_watch which widgets and windows at or below an object are shown, hidden
///        and deleted. The server's `windows` source is one. Main thread.
class SONDE_CORE_EXPORT VisibilityWatching
{
public:
    /// @brief Called for each change, as it happens; for a deletion, soon after.
    using Report = std::function<void(const VisibilityChange &change)>;

    VisibilityWatching() = default;
    Q_DISABLE_COPY_MOVE(VisibilityWatching)
    /// @brief Ends every watch.
    virtual ~VisibilityWatching() = default;

    /// @brief Whether @p object is a widget or a window, so that it can be watched.
    virtual bool canWatch(const QObject *object) const = 0;
    /// @brief Calls @p report for what happens at or below @p root, as watch @p id, until
    ///        unwatch().
    virtual void watch(int id, QObject *root, Report report) = 0;
    /// @brief Ends watch @p id, once it has reported what already happened.
    virtual void unwatch(int id) = 0;
};

} // namespace Sonde::Detail

// For qobject_cast(), as an application may be built without RTTI.
Q_DECLARE_INTERFACE(Sonde::Detail::VisibilityWatching, "sonde.VisibilityWatching")
