#pragma once

/// @file windoweventsource_p.h
/// @brief Private: the `windows` event source, which windows are shown, hidden and deleted, and
///        the watches of the widgets inside them (design 0151).

#include "eventstack_p.h"
#include "visibility_p.h"

#include <sonde/eventsource.h>
#include <sonde/sonde_gui_export.h>

#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QObjectList>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QStringList>

#include <map>
#include <optional>

namespace Sonde {

/// @brief What Sonde::Widgets knows of a widget, as Sonde::Gui doesn't link QtWidgets.
struct WidgetFacts
{
    bool isWindow = false; ///< It is a window.
    bool visible = false; ///< It is visible, as Qt sees it.
    bool parentVisible = true; ///< So is what it is in, if anything; true for a window.
    bool explicitly = false; ///< It was itself shown or hidden, not only with its parent.
    bool offScreen = false; ///< It has Qt::WA_DontShowOnScreen.
    Qt::WindowType type = Qt::Widget; ///< Its window type.
};

/// @brief Sonde::Widgets' answers about widgets.
struct WidgetHooks
{
    /// @brief The facts of a widget. It may be in its destructor.
    WidgetFacts (*facts)(const QObject *widget) = nullptr;
    /// @brief The windows that are widgets.
    QObjectList (*windows)() = nullptr;
};

/// @brief Reports each window that is shown, hidden or deleted, with the code behind it, as
///        events from source "windows"; and to signal_watch, each widget at or below an object.
class WindowEventSource : public EventSource, public Detail::VisibilityWatching
{
    Q_OBJECT
    Q_INTERFACES(Sonde::Detail::VisibilityWatching)

public:
    /// @brief A source that listens from now on.
    explicit WindowEventSource(QObject *parent = nullptr);

    /// @brief Hears of widgets and windows being shown, hidden and deleted.
    bool eventFilter(QObject *watched, QEvent *event) override;

    bool canWatch(const QObject *object) const override;
    void watch(int id, QObject *root, Report report) override;
    void unwatch(int id) override;

    /// @brief Notes the windows that are visible already, so that their going is reported.
    void noteVisibleWindows();

private:
    /// @brief What is remembered of a visible window, for when it is a mere QWidget again.
    struct Window
    {
        QStringList classes; ///< Its classes, its own first, up to Qt's.
        QString description; ///< It, in a few words.
        QString title; ///< Its title when it was last looked at.
        QString type; ///< Its window type's name.
    };
    /// @brief One watch of signal_watch's.
    struct Watch
    {
        const QObject *root = nullptr; ///< What it watches, and below.
        Report report; ///< Who is told.
    };
    /// @brief A deletion that is reported unless what it was in is being deleted as well.
    struct Deletion
    {
        Detail::VisibilityChange change; ///< What to say.
        const QObject *parent = nullptr; ///< What it is in; a key only.
        std::optional<Window> window; ///< Set if it is one for the source itself.
        QList<int> watches; ///< The watches it is for.
        bool gone = false; ///< Its destructor has got to the end: its address may be reused.
    };

    /// @brief A widget was shown, or shown again with what it is in.
    void widgetShown(QObject *widget, bool itself, const void *below);
    /// @brief @p object, a widget or a window, was hidden.
    void hidden(QObject *object, const void *below);
    /// @brief A widget's destructor is at its end.
    void widgetDestroyed(QObject *widget, const void *below);
    /// @brief A window that isn't a widget's was shown.
    void quickShown(QObject *window, const void *below);

    /// @brief Notes that Qt is about to give @p receiver an input event of type @p type.
    void inputDelivered(const QObject *receiver, QEvent::Type type, const void *below);
    /// @brief The code that is running, from the caller at return address @p below on.
    std::optional<Detail::EventStack> stack(const void *below, const QObject *object,
                                            const QStringList &classes) const;
    /// @brief The watches that @p object is in.
    QList<int> watchesOf(const QObject *object) const;
    /// @brief Whether @p object is a window that the source itself reports.
    static bool isReported(QObject *object);
    /// @brief What to remember of @p window.
    static Window remembered(QObject *window);
    /// @brief Tells everybody of @p change.
    void report(const Detail::VisibilityChange &change, const std::optional<Window> &window,
                const QList<int> &watches);
    /// @brief Keeps a deletion of @p object until checkDeletions().
    void addDeletion(QObject *object, Deletion deletion);
    /// @brief What is in @p parent, which is being deleted, goes with it.
    void settleDeletions(const QObject *parent);
    /// @brief Reports the deletions that are left.
    void reportDeletions();

    QHash<const QObject *, Window> m_windows; ///< The visible windows.
    std::map<int, Watch> m_watches; ///< By id.
    /// @brief The visible widgets in a watch, and their classes, own first.
    QHash<const QObject *, QStringList> m_visible;
    QHash<const QObject *, Deletion> m_deletions; ///< Not reported yet.
    QList<const QObject *> m_order; ///< Their keys, in order.
    QMultiHash<const QObject *, const QObject *> m_inside; ///< Their keys, by parent.
    std::optional<Detail::EventStack> m_input; ///< Where the last input event was delivered.
    const QMetaObject *m_inputReceiver = nullptr; ///< Its receiver's class, one of Qt's.
    QEvent::Type m_inputType = QEvent::None; ///< Its type.
    const QObject *m_deletedLater = nullptr; ///< What deleteLater()'s event is for; a key only.
    bool m_scheduled = false; ///< Whether reportDeletions() is due.
};

namespace Gui {

/// @brief Sets how the `windows` source asks about widgets. Sonde::Widgets calls it.
SONDE_GUI_EXPORT void setWidgetHooks(const WidgetHooks &hooks);

} // namespace Gui

} // namespace Sonde
