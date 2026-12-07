#pragma once

/// @file guiintegration.h
/// @brief Sonde::GuiIntegration and the Sonde::Gui window helpers.

#include <sonde/expected.h>
#include <sonde/global.h>
#include <sonde/sonde_gui_export.h>

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QMargins>
#include <QtCore/QModelIndex>
#include <QtCore/QObject>
#include <QtCore/QRectF>
#include <QtCore/QStringList>
#include <QtGui/QImage>

#include <memory>
#include <optional>

QT_BEGIN_NAMESPACE
class QAbstractItemModel;
class QWindow;
QT_END_NAMESPACE

namespace Sonde {

/// @brief Where something is on screen: the window that shows it, and its rectangle there.
struct ScreenRect
{
    QWindow *window = nullptr; ///< The window that shows it.
    QRectF rect; ///< Its rectangle, in the window's (logical) coordinates.
};

/// @brief One step of where focus is (design 0053): an object, and how it holds focus.
struct FocusStep
{
    QObject *object = nullptr; ///< The object.
    QString how; ///< How it holds focus: "the window's focus object", "the scene's focus item".
};

/// @brief Whether cellGeometry() may scroll the view to show the cell.
enum class ScrollToCell {
    No, ///< Leave the view as it is; a cell scrolled out of sight isn't shown.
    Yes, ///< Scroll the view first, if the cell is out of sight.
};

/// @brief What an integration knows about how one object may overflow, for layout_overflow.
struct OverflowFacts
{
    bool clips = false; ///< Its children are cut off at its bounds.
    QObject *scrolledContent = nullptr; ///< The child it scrolls, if it is a scrolling view.
    QMarginsF allowed; ///< How far it may extend past its parent by design, per side.
    QStringList causes; ///< What placed it, e.g. "anchors.bottomMargin: -12".
    bool decoration = false; ///< Looks like a decoration: no children, text or input.
};

/// @brief An open popup (menu, drop-down, tooltip) that belongs to an object, for layout_overflow.
struct OpenPopup
{
    QObject *popup = nullptr; ///< The popup.
    QObject *opener = nullptr; ///< The object it belongs to.
    QRectF rect; ///< Where it is, in global coordinates.
    QRectF bounds; ///< What it must stay inside, in global coordinates.
    QString boundsName; ///< What the bounds are, e.g. "the window" or "the screen".
    /// @brief The popup's own window, if it has one; nullptr if it is drawn in its
    ///        opener's window (so a screenshot of that window shows it).
    QWindow *window = nullptr;
};

/// @brief Hooks that let a UI toolkit built on QtGui (Qt Widgets, Qt Quick or
///        your own) tell the GUI tools how to grab, hit-test and locate its objects.
///
/// Every method has a "not handled" default, so an integration only
/// implements what it knows about. Integrations are consulted in registration
/// order until one handles a request: a hook returns notHandled() for an
/// object that isn't its own, so the next integration is asked, and a
/// failure() for one that is but can't be answered for (it is hidden, say),
/// which ends the search with that error (design 0031).
class SONDE_GUI_EXPORT GuiIntegration
{
public:
    /// @brief Destroys the integration.
    virtual ~GuiIntegration();

    /// @brief Unique name; registering another integration with the same name replaces this one.
    virtual QString name() const = 0;

    /// @brief Renders the window's contents.
    /// @return The image, notHandled(), or a failure; the platform's grab
    ///         (QScreen::grabWindow()) is tried if no integration renders it.
    virtual Expected<QImage> grabWindow(QWindow *window)
    {
        Q_UNUSED(window);
        return notHandled();
    }

    /// @brief Where @p object is on screen.
    /// @return Its window and rectangle, notHandled(), or a failure that says why it
    ///         isn't shown (hidden, say).
    virtual Expected<ScreenRect> objectGeometry(QObject *object)
    {
        Q_UNUSED(object);
        return notHandled();
    }

    /// @brief The object that represents a top-level window in the object tree
    ///        (e.g. its QWidget), or notHandled() to use the QWindow itself.
    virtual Expected<QObject *> objectForWindow(QWindow *window)
    {
        Q_UNUSED(window);
        return notHandled();
    }

    /// @brief Visual children of @p object if they differ from QObject::children(),
    ///        or notHandled().
    virtual Expected<QObjectList> children(QObject *object)
    {
        Q_UNUSED(object);
        return notHandled();
    }

    /// @brief The deepest object at @p pos (window coordinates), or notHandled().
    virtual Expected<QObject *> objectAt(QWindow *window, const QPointF &pos)
    {
        Q_UNUSED(window);
        Q_UNUSED(pos);
        return notHandled();
    }

    /// @brief Everything at @p pos (window coordinates) that the integration can list, topmost
    ///        first, such as the items of a Graphics View under the point (design 0052), or
    ///        notHandled().
    /// @since 1.6
    virtual Expected<QObjectList> objectsAt(QWindow *window, const QPointF &pos)
    {
        Q_UNUSED(window);
        Q_UNUSED(pos);
        return notHandled();
    }

    /// @brief Where focus goes below @p focus, one step: a Graphics View's scene focus item,
    ///        a proxy item's widget's own focus widget (design 0053), or notHandled().
    /// @since 1.6
    virtual Expected<FocusStep> focusBelow(QObject *focus)
    {
        Q_UNUSED(focus);
        return notHandled();
    }

    /// @brief What reacts to hover at @p pos (window coordinates), topmost first: Graphics
    ///        View items that accept hover events, Qt Quick items that accept hover or have a
    ///        hover handler (design 0053); or notHandled().
    /// @since 1.6
    virtual Expected<QObjectList> hoverAt(QWindow *window, const QPointF &pos)
    {
        Q_UNUSED(window);
        Q_UNUSED(pos);
        return notHandled();
    }

    /// @brief What stops hover events reaching what is at @p pos in @p window, such as an
    ///        item or widget that has grabbed the mouse, as a phrase for the pointer tools'
    ///        replies ("@0x... Ruler has grabbed the mouse in @0x... QGraphicsScene"); an
    ///        empty string if nothing does; or notHandled() (design 0070).
    /// @since 1.12
    virtual Expected<QString> hoverBlocker(QWindow *window, const QPointF &pos)
    {
        Q_UNUSED(window);
        Q_UNUSED(pos);
        return notHandled();
    }

    /// @brief The item model @p object shows (it is a view, combo box, ...), or notHandled().
    virtual Expected<QAbstractItemModel *> model(QObject *object)
    {
        Q_UNUSED(object);
        return notHandled();
    }

    /// @brief Where cell @p index of view @p view is on screen.
    /// @param view The view showing the cell's model.
    /// @param index The cell.
    /// @param scroll Whether to scroll the view so the cell is visible first.
    /// @return Its window and rectangle, notHandled(), or a failure that says why
    ///         the cell isn't shown.
    virtual Expected<ScreenRect> cellGeometry(QObject *view, const QModelIndex &index,
                                              ScrollToCell scroll)
    {
        Q_UNUSED(view);
        Q_UNUSED(index);
        Q_UNUSED(scroll);
        return notHandled();
    }

    /// @brief Layout facts about @p object for layout_explain (size hints, policies,
    ///        margins, clipping, ...), or notHandled().
    virtual Expected<QJsonObject> layoutInfo(QObject *object)
    {
        Q_UNUSED(object);
        return notHandled();
    }

    /// @brief What this integration knows about how @p object may overflow, or notHandled().
    virtual Expected<OverflowFacts> overflowFacts(QObject *object)
    {
        Q_UNUSED(object);
        return notHandled();
    }

    /// @brief The open popups that belong to @p root or an object below it.
    ///        Every integration is asked, and the lists are joined.
    virtual QList<OpenPopup> openPopups(QObject *root)
    {
        Q_UNUSED(root);
        return { };
    }
    /// @brief The views in @p window still scrolling on their own: a flick, kinetic
    ///        scrolling, or an animated wheel scroll. Every integration is asked.
    ///
    /// A press on a moving view stops it instead of reaching what is under it,
    /// so the input tools wait for these to stop before they reply.
    virtual QObjectList movingViews(QWindow *window)
    {
        Q_UNUSED(window);
        return { };
    }
    /// @brief Fields this integration adds to app_info's answer, such as the state of a
    ///        feature it provides. Every integration is asked.
    virtual QJsonObject appInfo() { return { }; }

    /// @brief Whether row @p index of tree view @p view is expanded (design 0037).
    /// @return The answer, or notHandled() if @p view isn't a tree view this
    ///         integration knows.
    virtual Expected<bool> isExpanded(QObject *view, const QModelIndex &index)
    {
        Q_UNUSED(view);
        Q_UNUSED(index);
        return notHandled();
    }

    /// @brief Where header section @p section of view @p view is on screen (design 0037).
    /// @param view The view.
    /// @param orientation Qt::Horizontal for a column's header, Qt::Vertical for a row's.
    /// @param section The column or row.
    /// @param scroll Whether to scroll the view so the section is visible first.
    /// @return Its window and rectangle, notHandled(), or a failure that says why the
    ///         section isn't shown.
    virtual Expected<ScreenRect> headerGeometry(QObject *view, Qt::Orientation orientation,
                                                int section, ScrollToCell scroll)
    {
        Q_UNUSED(view);
        Q_UNUSED(orientation);
        Q_UNUSED(section);
        Q_UNUSED(scroll);
        return notHandled();
    }

    /// @brief Shows the hand-over panel in @p window (design 0048): a small panel over a
    ///        corner of the window's contents, drawn by the toolkit, that shows who has
    ///        control and lets the user pass it.
    /// @param window The window to draw it in.
    /// @param state Its state, to show and follow: the properties `turn` ("agent", "user"
    ///        or "question"), `message`, `time`, `corner` ("bottomRight", "bottomLeft",
    ///        "topRight", "topLeft") and `folded` (writable), with notify signals; the
    ///        panel's button calls its invokable `handTo(to, reply)`. It outlives the panel.
    /// @return The panel, which must have the dynamic property `sondeHandoverPanel` set
    ///         to true so the tools leave it out; it is deleted to remove it. Or
    ///         notHandled(), or a failure that says why it can't be shown.
    /// @since 1.5
    virtual Expected<QObject *> createHandoverPanel(QWindow *window, QObject *state)
    {
        Q_UNUSED(window);
        Q_UNUSED(state);
        return notHandled();
    }

    /// @brief A window drawn inside @p object, such as the scene of a QQuickWidget (design
    ///        0065): that window, and where it is drawn, in the coordinates of the window
    ///        that shows @p object. Finding what is at a point (Gui::objectAt(),
    ///        Gui::hoverAt(), Gui::objectsAt()) goes on into it. Or notHandled().
    /// @since 1.11
    virtual Expected<ScreenRect> embeddedWindow(QObject *object)
    {
        Q_UNUSED(object);
        return notHandled();
    }
};

/// @brief Window lookup, grabbing and geometry, dispatched to the registered
///        GuiIntegration objects. Use from the GUI thread.
namespace Gui {

/// @brief Registers @p integration, replacing one with the same name().
SONDE_GUI_EXPORT void registerIntegration(std::unique_ptr<GuiIntegration> integration);

/// @brief Finds a window.
///
/// An empty spec picks the focus window, then a modal window, then the first
/// visible normal window. Otherwise the spec may be a window id ("@0x..."),
/// an exact or partial title (case-insensitive), an objectName, or an object
/// spec for anything inside a window.
/// @return The window, or a failure that lists the visible windows.
SONDE_GUI_EXPORT Expected<QWindow *> findWindow(const QString &spec);

/// @brief All visible top-level windows.
SONDE_GUI_EXPORT QList<QWindow *> visibleWindows();

/// @brief Where focus is, from the focus window's focus object down to where it really is,
///        outermost first (see GuiIntegration::focusBelow()); empty if no window has focus.
/// @since 1.6
SONDE_GUI_EXPORT QList<FocusStep> focusChain();

/// @brief What reacts to hover at @p pos, topmost first (see GuiIntegration::hoverAt()).
/// @since 1.6
SONDE_GUI_EXPORT QObjectList hoverAt(QWindow *window, const QPointF &pos);

/// @brief What stops hover events reaching what is at @p pos in @p window, or an empty
///        string (see GuiIntegration::hoverBlocker()).
/// @since 1.12
SONDE_GUI_EXPORT QString hoverBlocker(QWindow *window, const QPointF &pos);

/// @brief Everything at @p pos that an integration lists, topmost first (see
///        GuiIntegration::objectsAt()); empty if none does.
/// @since 1.6
SONDE_GUI_EXPORT QObjectList objectsAt(QWindow *window, const QPointF &pos);

/// @brief Where @p object is on screen (see GuiIntegration::objectGeometry()).
///        A QWindow is its own window with its full rectangle.
/// @return Its window and rectangle, or a failure that says why it isn't shown.
SONDE_GUI_EXPORT Expected<ScreenRect> objectGeometry(QObject *object);

/// @brief The object representing @p window in the object tree: what an integration
///        reports (its QWidget, say), else the window itself.
SONDE_GUI_EXPORT QObject *objectForWindow(QWindow *window);

/// @brief The deepest object at @p pos in @p window, or nullptr if there is none.
SONDE_GUI_EXPORT QObject *objectAt(QWindow *window, const QPointF &pos);

/// @brief Renders @p window (device pixels).
/// @return The image, or a failure that says why it couldn't be grabbed.
SONDE_GUI_EXPORT Expected<QImage> grabWindow(QWindow *window);

/// @brief One-line summary: `@id Class "Title"`.
SONDE_GUI_EXPORT QString describeWindow(QWindow *window);

/// @brief The item model @p object is or shows, or nullptr if none.
///
/// Unlike GuiIntegration::model(), which only answers for views, it also accepts a
/// model itself, and falls back to the object's "model" property.
SONDE_GUI_EXPORT QAbstractItemModel *modelFor(QObject *object);

/// @brief Where cell @p index of @p view is (see GuiIntegration::cellGeometry()).
/// @return Its window and rectangle, or a failure that says why it isn't shown.
SONDE_GUI_EXPORT Expected<ScreenRect> cellGeometry(QObject *view, const QModelIndex &index,
                                                   ScrollToCell scroll);

/// @brief Whether row @p index of tree view @p view is expanded (see
///        GuiIntegration::isExpanded()), or a failure if no integration knows.
SONDE_GUI_EXPORT Expected<bool> isExpanded(QObject *view, const QModelIndex &index);

/// @brief Where a header section of @p view is (see GuiIntegration::headerGeometry()).
/// @return Its window and rectangle, or a failure that says why it isn't shown.
SONDE_GUI_EXPORT Expected<ScreenRect> headerGeometry(QObject *view, Qt::Orientation orientation,
                                                     int section, ScrollToCell scroll);

/// @brief Shows the hand-over panel in @p window (see GuiIntegration::createHandoverPanel()).
/// @return The panel, or a failure if no integration can draw one in that window.
/// @since 1.5
SONDE_GUI_EXPORT Expected<QObject *> createHandoverPanel(QWindow *window, QObject *state);

/// @brief Whether @p object is the hand-over panel or inside it (design 0048): Sonde's, not
///        the application's, so the tools leave it out.
/// @since 1.5
SONDE_GUI_EXPORT bool isHandoverPanel(const QObject *object);

/// @brief Layout facts about @p object (see GuiIntegration::layoutInfo()), or a
///        failure if no integration knows its layout.
SONDE_GUI_EXPORT Expected<QJsonObject> layoutInfo(QObject *object);

/// @brief Overflow facts about @p object (see GuiIntegration::overflowFacts()), or a
///        failure if no integration knows about it.
SONDE_GUI_EXPORT Expected<OverflowFacts> overflowFacts(QObject *object);

/// @brief The open popups below @p root, from every integration (see GuiIntegration::openPopups()).
SONDE_GUI_EXPORT QList<OpenPopup> openPopups(QObject *root);
/// @brief The views in @p window still scrolling, from every integration
///        (see GuiIntegration::movingViews()).
SONDE_GUI_EXPORT QObjectList movingViews(QWindow *window);
/// @brief The fields every integration adds to app_info (see GuiIntegration::appInfo()).
SONDE_GUI_EXPORT QJsonObject appInfo();

} // namespace Gui
} // namespace Sonde
