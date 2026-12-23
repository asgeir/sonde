#pragma once

/// @file focuseventsource_p.h
/// @brief Private: the `focus` event source, where keyboard focus goes and why (design 0053).

#include "eventstack_p.h"

#include <sonde/eventsource.h>
#include <sonde/sonde_gui_export.h>

#include <QtCore/QPointer>
#include <QtCore/QStringList>

#include <optional>

namespace Sonde {

/// @brief Reports each change of where focus really is (Gui::focusChain()'s deepest object),
///        with the reason, as events from source "focus".
class FocusEventSource : public EventSource
{
    Q_OBJECT

public:
    /// @brief A source that listens from now on.
    explicit FocusEventSource(QObject *parent = nullptr);

    /// @brief Hears of focus events (for their reason) anywhere in the application.
    bool eventFilter(QObject *watched, QEvent *event) override;

    /// @brief Focus may have moved, for @p reason: looked at once the application settles.
    void mayHaveChanged(Qt::FocusReason reason);

private:
    /// @brief Takes the stack of a change of focus of @p object, from the caller at return
    ///        address @p below on (design 0150).
    void takeStack(const void *below, const QObject *object);
    /// @brief Emits an event if the deepest focus object changed.
    void check();

    QPointer<QObject> m_last; ///< The deepest focus object last reported.
    QStringList m_lastChain; ///< Its chain, described, deepest first.
    Qt::FocusReason m_reason = Qt::OtherFocusReason; ///< The latest reason heard.
    /// @brief The code that moved focus last, since the last check().
    std::optional<Detail::EventStack> m_stack;
    bool m_scheduled = false; ///< Whether check() is due.
};

namespace Gui {

/// @brief Focus may have moved in a way Qt's signals don't show, such as a Graphics View
///        scene's focus item: every focus source looks again (design 0053).
SONDE_GUI_EXPORT void focusMayHaveChanged(Qt::FocusReason reason);

} // namespace Gui

} // namespace Sonde
