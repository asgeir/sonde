/// @file windowtools.cpp
/// @brief The window_list, window_resize, screenshot, object_at and layout_explain
///        tools, app_info's GUI fields, and installStandardTools().

#include "focuseventsource_p.h"
#include "windoweventsource_p.h"
#include "guiintegration_p.h"
#include "handover_p.h"
#include "inputtools_p.h"
#include "instance_p.h"
#include "overflowtools_p.h"
#include "screenshotregion_p.h"
#include "server_p.h"

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/instance.h>
#include <sonde/introspectiontools.h>
#include <sonde/logeventsource.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>
#include <sonde/stalleventsource.h>
#include <sonde/standin.h>

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMetaEnum>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtGui/QWindow>

#include <utility>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief Default longest edge of a screenshot, in logical pixels (design 0045).
constexpr int kDefaultMaxScreenshotSize = 1024;
/// @brief The longest edge a model sees without scaling it down itself, named in the hint.
constexpr int kDetailedScreenshotSize = 1568;

/// @brief A rectangle as {x, y, width, height}.
QJsonObject rectJson(const QRectF &r)
{
    return QJsonObject{ { QStringLiteral("x"), r.x() },
                        { QStringLiteral("y"), r.y() },
                        { QStringLiteral("width"), r.width() },
                        { QStringLiteral("height"), r.height() } };
}

/// @brief @p value as QMetaEnum takes it: quint64 since Qt 6.9, int before.
///
/// Converting a negative value to quint64 sign-extends it, which Qt 6.9 expects.
auto metaEnumValue(int value)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return static_cast<quint64>(value);
#else
    return value;
#endif
}

/// @brief The key name of a Q_ENUM value (or its number).
template <typename E>
QString enumKey(E value)
{
    const QMetaEnum me = QMetaEnum::fromType<E>();
    const char *key = me.valueToKey(metaEnumValue(static_cast<int>(value)));
    return key ? QString::fromLatin1(key) : QString::number(static_cast<int>(value));
}

/// @brief A window_list entry.
QJsonObject windowJson(QWindow *w)
{
    const QObject *o = Gui::objectForWindow(w);
    QJsonObject j{
        { QStringLiteral("id"), idFor(o ? o : w) }, // what the tree shows (design 0056)
        { QStringLiteral("class"), QString::fromLatin1((o ? o : w)->metaObject()->className()) },
        { QStringLiteral("title"), w->title() },
        { QStringLiteral("type"), enumKey(w->type()) },
        { QStringLiteral("geometry"), rectJson(w->geometry()) },
        { QStringLiteral("visible"), w->isVisible() },
        { QStringLiteral("exposed"), w->isExposed() },
        { QStringLiteral("active"), w->isActive() },
        { QStringLiteral("modality"), enumKey(w->modality()) },
        { QStringLiteral("devicePixelRatio"), w->devicePixelRatio() },
    };
    if (o)
        j.insert(QStringLiteral("object"), idFor(o));
    const QString name = o ? o->objectName() : w->objectName();
    if (!name.isEmpty())
        j.insert(QStringLiteral("objectName"), name);
    if (w->screen())
        j.insert(QStringLiteral("screen"), w->screen()->name());
    if (w == QGuiApplication::focusWindow())
        j.insert(QStringLiteral("focus"), true);
    if (w->property("sondeCreatedWindow").toBool())
        j.insert(QStringLiteral("createdBy"), QStringLiteral("ui_open"));
    // The keys input_keys holds down in it (design 0163).
    QJsonArray held;
    for (const Input::HeldKey &k : Input::heldKeys(w))
        held.append(k.name);
    if (!held.isEmpty())
        j.insert(QStringLiteral("held"), held);
    // And the mouse buttons input_click holds down in it (design 0185).
    QPointer<QWindow> pressedIn;
    if (const Qt::MouseButtons buttons = Input::heldButtons(&pressedIn);
        buttons != Qt::NoButton && pressedIn == w) {
        j.insert(QStringLiteral("heldButtons"),
                 QJsonArray::fromStringList(
                         Input::buttonWords(buttons).split(QStringLiteral(", "))));
    }
    return j;
}

// --- app_info ------------------------------------------------------------

/// @brief Adds app_info's fields that need Qt GUI to @p info (design 0156): Core's app_info
///        has the rest.
void moreAppInfo(QJsonObject &info)
{
    QJsonArray screens;
    for (const QScreen *s : QGuiApplication::screens()) {
        screens.append(
                QJsonObject{ { QStringLiteral("name"), s->name() },
                             { QStringLiteral("geometry"), rectJson(s->geometry()) },
                             { QStringLiteral("devicePixelRatio"), s->devicePixelRatio() } });
    }
    info.insert(QStringLiteral("platform"), QGuiApplication::platformName());
    info.insert(QStringLiteral("applicationState"), enumKey(QGuiApplication::applicationState()));
    // Whether the keyboard tools can act in the background as in an active window (0079).
    info.insert(QStringLiteral("activateInsideQt"), Input::activateInsideQtState());
    info.insert(QStringLiteral("screens"), screens);
    if (QWindow *w = QGuiApplication::focusWindow())
        info.insert(QStringLiteral("focusWindow"), Gui::describeWindow(w));
    // What keeps input from the other windows, and the application from quitting (design
    // 0193).
    if (QWindow *modal = QGuiApplication::modalWindow()) {
        QJsonObject waiting = Input::waitingFor(modal);
        waiting.insert(QStringLiteral("modality"), enumKey(modal->modality()));
        info.insert(QStringLiteral("modalWindow"), waiting);
    }
    if (const QObject *f = QGuiApplication::focusObject())
        info.insert(QStringLiteral("focusObject"), describe(f));
    // Where focus really is, deepest first (design 0053): below a Graphics View, the scene's
    // focus item, and a proxied widget's own focus widget.
    QJsonArray focus;
    const QList<FocusStep> chain = Gui::focusChain();
    for (auto it = chain.crbegin(); it != chain.crend(); ++it) {
        focus.append(QJsonObject{ { QStringLiteral("object"), describe(it->object) },
                                  { QStringLiteral("how"), it->how } });
    }
    if (!focus.isEmpty())
        info.insert(QStringLiteral("focus"), focus);
    const QJsonObject extra = Gui::appInfo();
    for (auto it = extra.begin(); it != extra.end(); ++it)
        info.insert(it.key(), it.value());
}

// --- window_list --------------------------------------------------------

/// @brief The window_list tool.
ToolResult listWindows(const QJsonObject &args)
{
    const bool all = args.value(QStringLiteral("includeHidden")).toBool(false);
    QJsonArray list;
    for (QWindow *w : QGuiApplication::topLevelWindows()) {
        if (all || w->isVisible())
            list.append(windowJson(w));
    }
    return ToolResult::structured(QJsonObject{ { QStringLiteral("windows"), list } });
}

/// @brief Registers window_list.
void installListWindows(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("window_list");
    def.title = QStringLiteral("List windows");
    def.description = QStringLiteral(
            "Top-level windows: id, class, title, type, geometry, visibility and focus.");
    def.inputSchema = Schema::object({
            { QStringLiteral("includeHidden"),
              Schema::property(JsonType::Boolean, QStringLiteral("Include hidden windows.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, listWindows);
}

// --- screenshot ----------------------------------------------------------

/// @brief What a screenshot shows: a window, and the part of it to keep.
struct Capture
{
    QWindow *window = nullptr; ///< Window to grab.
    QRectF crop; ///< Region to keep, in window coordinates.
    QString what; ///< Description of the window or object, for the reply.
    /// @brief The object's whole rectangle, if only part of it is visible (crop is that
    ///        part); empty otherwise (design 0066).
    QRectF whole;
    QString clippedBy; ///< What cuts the object off, if whole is set.
    /// @brief Whether it is a region, taken at the window's device pixels (design 0182);
    ///        otherwise at its logical pixels.
    bool region = false;
    QString cut; ///< What the reply says of a region cut to the window's edge, if it was.
};

/// @brief "QWidget#tagsRow", or "the window's edge" for nullptr.
QString clipperName(const QObject *clipper)
{
    return clipper ? describeBrief(clipper) : QStringLiteral("the window's edge");
}

/// @brief The part of @p object, at @p rect in @p window, that isn't cut off by an
///        ancestor that clips it or by the window (design 0066).
/// @param clipper Receives the outermost ancestor that cut part of it off, or nullptr if
///        the window's edge did; unchanged if nothing did.
QRectF visiblePart(QObject *object, const QRectF &rect, const QWindow *window,
                   const QObject **clipper)
{
    QRectF shown = rect;
    // Up through QObject parents, and a stand-in's owner (design 0052).
    const auto up = [](QObject *x) { return x->parent() ? x->parent() : standInParent(x); };
    for (QObject *p = up(object); p; p = up(p)) {
        if (!Gui::overflowFacts(p).value_or(OverflowFacts{ }).clips)
            continue;
        const auto where = Gui::objectGeometry(p);
        if (!where || where->window != window)
            continue;
        const QRectF cut = shown.intersected(where->rect);
        if (cut != shown)
            *clipper = p;
        shown = cut;
        if (shown.isEmpty())
            return shown; // nothing left for an outer ancestor to cut
    }
    const QRectF cut = shown.intersected(QRectF(QPointF(0, 0), QSizeF(window->size())));
    if (cut != shown)
        *clipper = nullptr;
    return cut;
}

/// @brief Sets @p c's crop to @p asked, in @p c's window, cut to its edge; false, with
///        @p error, if none of it is in the window (design 0182).
bool regionIn(Capture &c, const QRectF &asked, QString *error)
{
    const QRectF bounds(QPointF(0, 0), QSizeF(c.window->size()));
    c.crop = asked.intersected(bounds);
    if (c.crop.isEmpty()) {
        *error = QStringLiteral("The region (%1, %2) %3 × %4 is outside %5, which is %6 × %7")
                         .arg(asked.x())
                         .arg(asked.y())
                         .arg(asked.width())
                         .arg(asked.height())
                         .arg(Gui::describeWindow(c.window))
                         .arg(bounds.width())
                         .arg(bounds.height());
        return false;
    }
    c.region = true;
    c.cut = Detail::cutNote(asked, c.crop, QStringLiteral("the window's edge"));
    return true;
}

/// @brief Sets @p c to @p region of @p args' window, or around its object (design 0182);
///        false, with @p error, if there is no such window or object, or the region is
///        outside it.
bool regionCapture(Capture &c, const QJsonObject &args, const Detail::ScreenshotRegion &region,
                   QString *error)
{
    if (region.rect) {
        const auto window = Gui::findWindow(args.value(QStringLiteral("window")).toString());
        if (!window) {
            *error = window.error().message;
            return false;
        }
        c.window = *window;
        if (!regionIn(c, Detail::withMargin(*region.rect, region.margin), error))
            return false;
        c.what = QStringLiteral("Region (%1, %2) %3 × %4 of %5") // what it shows, if cut
                         .arg(c.crop.x())
                         .arg(c.crop.y())
                         .arg(c.crop.width())
                         .arg(c.crop.height())
                         .arg(Gui::describeWindow(c.window));
        return true;
    }
    // An object and what is around it: a region of its window.
    const auto found = find(region.object);
    if (!found) {
        *error = found.error().message;
        return false;
    }
    const auto where = Gui::objectGeometry(*found);
    if (!where || !where->window) {
        *error = where ? QStringLiteral("%1 is not shown in a window").arg(describe(*found))
                       : where.error().message;
        return false;
    }
    c.window = where->window;
    c.what = QStringLiteral("%1 and %2 px around it").arg(describe(*found)).arg(region.margin);
    return regionIn(c, Detail::withMargin(where->rect, region.margin), error);
}

/// @brief Sets @p c to the whole of @p args' window; false, with @p error, if there is none.
bool wholeWindow(Capture &c, const QJsonObject &args, QString *error)
{
    const auto window = Gui::findWindow(args.value(QStringLiteral("window")).toString());
    if (!window) {
        *error = window.error().message;
        return false;
    }
    c.window = *window;
    c.crop = QRectF(QPointF(0, 0), QSizeF(c.window->size()));
    c.what = Gui::describeWindow(c.window);
    return true;
}

/// @brief Resolves the "object" or "window" argument of screenshot, and a region (design
///        0182).
/// @return The capture, or std::nullopt with @p error set.
std::optional<Capture> captureFor(const QJsonObject &args, QString *error)
{
    Capture c;
    const auto region = Detail::screenshotRegion(args, error);
    if (!region)
        return std::nullopt;
    if (region->isRegion()) {
        if (!regionCapture(c, args, *region, error))
            return std::nullopt;
    } else if (args.contains(QStringLiteral("object"))) {
        const auto found = find(args.value(QStringLiteral("object")).toString());
        if (!found) {
            *error = found.error().message;
            return std::nullopt;
        }
        QObject *o = *found;
        const auto where = Gui::objectGeometry(o);
        if (!where || !where->window) {
            *error = where ? QStringLiteral("%1 is not shown in a window").arg(describe(o))
                           : where.error().message;
            return std::nullopt;
        }
        c.window = where->window;
        c.what = describe(o);
        if (where->rect.isEmpty()) {
            // Nothing to show, and nothing cut it off: say so, rather than blame a clipper.
            *error = QStringLiteral("%1 has no area to show: it is %2x%3")
                             .arg(describeBrief(o))
                             .arg(where->rect.width())
                             .arg(where->rect.height());
            return std::nullopt;
        }
        const QObject *clipper = nullptr;
        c.crop = visiblePart(o, where->rect, c.window, &clipper);
        if (c.crop.isEmpty()) {
            *error = clipper ? QStringLiteral("%1 is entirely clipped by %2")
                                       .arg(describeBrief(o), clipperName(clipper))
                             : QStringLiteral("%1 is outside the window").arg(describeBrief(o));
            return std::nullopt;
        }
        if (c.crop != where->rect) {
            c.whole = where->rect;
            c.clippedBy = clipperName(clipper);
        }
    } else if (!wholeWindow(c, args, error)) {
        return std::nullopt;
    }
    if (!c.window->isVisible()) {
        *error = QStringLiteral("%1 is not visible").arg(Gui::describeWindow(c.window));
        return std::nullopt;
    }
    return c;
}

/// @brief Grabs @p c and scales it to logical size, or smaller to fit @p maxSize.
/// @param c What to capture.
/// @param maxSize Longest edge of the result.
/// @param scale Receives image pixels per logical pixel.
/// @param error Receives why it failed.
/// @return The image, or a null image.
QImage grabScaled(const Capture &c, int maxSize, double *scale, QString *error)
{
    const auto grabbed = Gui::grabWindow(c.window);
    if (!grabbed) {
        *error = grabbed.error().message;
        return { };
    }
    QImage image = *grabbed;

    const double dpr =
            c.window->width() > 0 ? static_cast<double>(image.width()) / c.window->width() : 1.0;
    const QRect pixelRect =
            QRectF(c.crop.x() * dpr, c.crop.y() * dpr, c.crop.width() * dpr, c.crop.height() * dpr)
                    .toAlignedRect()
            & image.rect();
    if (pixelRect.isEmpty()) {
        *error = QStringLiteral("%1 has an empty visible area").arg(c.what);
        return { };
    }
    image = image.copy(pixelRect);
    image.setDevicePixelRatio(1);

    // Logical resolution, so image pixels are window coordinates, unless that exceeds maxSize;
    // a region at the device pixels, for its detail (design 0182).
    const double natural = c.region ? dpr : 1.0;
    const double longest = qMax(c.crop.width(), c.crop.height()) * natural;
    *scale = natural * (longest > maxSize ? maxSize / longest : 1.0);
    const QSize outSize(qMax(1, qRound(c.crop.width() * *scale)),
                        qMax(1, qRound(c.crop.height() * *scale)));
    if (outSize != image.size())
        image = image.scaled(outSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return image;
}

/// @brief Encodes @p image as PNG, or as JPEG with @p quality if @p jpeg. Empty on failure.
QByteArray encodeImage(QImage image, bool jpeg, int quality)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    if (jpeg) {
        image.convertTo(QImage::Format_RGB32);
        image.save(&buffer, "JPEG", quality);
    } else {
        image.save(&buffer, "PNG");
    }
    return bytes;
}

/// @brief A line per open popup of @p window that has its own window, so a
///        screenshot of @p window doesn't show it (a combo box's list, a menu).
QString popupWindowsNote(QWindow *window)
{
    QString note;
    const QList<OpenPopup> popups = Gui::openPopups(window);
    for (const OpenPopup &p : popups) {
        if (!p.window || p.window == window)
            continue;
        note += QStringLiteral("\nNot in this image: an open popup of %1, in its own window; "
                               "capture it with window \"%2\".")
                        .arg(describeBrief(p.opener), ObjectTree::idFor(p.window));
    }
    return note;
}

/// @brief The window_screenshot tool.
ToolResult screenshot(const QJsonObject &args)
{
    QString error;
    const auto capture = captureFor(args, &error);
    if (!capture)
        return ToolResult::error(error);

    const int maxSize = qBound(
            64, args.value(QStringLiteral("maxSize")).toInt(kDefaultMaxScreenshotSize), 8192);
    double scale = 1.0;
    const QImage image = grabScaled(*capture, maxSize, &scale, &error);
    if (image.isNull())
        return ToolResult::error(error);

    const bool jpeg = args.value(QStringLiteral("format")).toString() == QLatin1StringView("jpeg");
    const QByteArray bytes = encodeImage(
            image, jpeg, qBound(1, args.value(QStringLiteral("quality")).toInt(85), 100));
    if (bytes.isEmpty())
        return ToolResult::error(QStringLiteral("Encoding the image failed"));

    const QRectF &crop = capture->crop;
    const QString mapping = qFuzzyCompare(scale, 1.0) && crop.topLeft().isNull()
            ? QStringLiteral("Image pixels are window coordinates.")
            : QStringLiteral(
                      "Window coordinate = (%1 + px / %2, %3 + py / %2) for image pixel (px, py).")
                      .arg(crop.x())
                      .arg(scale)
                      .arg(crop.y());
    // Scaled down below what a model would see: say how to get the detail (design 0045).
    const QString hint = scale < 1.0 && maxSize < kDetailedScreenshotSize
            ? QStringLiteral("\nScaled to %1%: pass maxSize (up to %2), or object to crop, "
                             "for detail.")
                      .arg(qRound(scale * 100))
                      .arg(kDetailedScreenshotSize)
            : QString();
    // Only part of the object is visible: the image is that part (design 0066).
    QString clipped;
    if (!capture->whole.isEmpty()) {
        const QRectF &w = capture->whole;
        const double visible = (crop.width() * crop.height()) / (w.width() * w.height());
        clipped = QStringLiteral("\nOnly %1% of it is visible, clipped by %2: the image shows "
                                 "that part. The whole object is %3x%4 at (%5, %6).")
                          .arg(qRound(visible * 100))
                          .arg(capture->clippedBy)
                          .arg(w.width())
                          .arg(w.height())
                          .arg(w.x())
                          .arg(w.y());
    }
    return ToolResult()
            .addImage(bytes, jpeg ? QStringLiteral("image/jpeg") : QStringLiteral("image/png"))
            .addText(QStringLiteral("%1, %2x%3 px. %4")
                             .arg(capture->what)
                             .arg(image.width())
                             .arg(image.height())
                             .arg(mapping)
                     + capture->cut + clipped + hint + popupWindowsNote(capture->window));
}

/// @brief Registers screenshot.
void installScreenshot(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("window_screenshot");
    def.title = QStringLiteral("Screenshot");
    def.description = QStringLiteral(
            "Capture a window, or an object or region (x, y, width, height) of it, as an image.");
    def.inputSchema = Schema::object({
            { QStringLiteral("window"),
              Schema::property(JsonType::String, QStringLiteral("Window.")) },
            { QStringLiteral("object"),
              Schema::property(JsonType::String, QStringLiteral("Object spec to crop to.")) },
            { QStringLiteral("x"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("y"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("width"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("height"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("margin"),
              Schema::property(JsonType::Number, QStringLiteral("Px around object or region.")) },
            { QStringLiteral("maxSize"),
              Schema::property(JsonType::Integer, QStringLiteral("Longest edge.")) },
            { QStringLiteral("format"),
              Schema::enumProperty({ QStringLiteral("png"), QStringLiteral("jpeg") },
                                   QStringLiteral("Image format.")) },
            { QStringLiteral("quality"),
              Schema::property(JsonType::Integer, QStringLiteral("JPEG quality 1-100.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, screenshot);
}

// --- window_resize ---------------------------------------------------------

/// @brief How often window_resize checks whether the new size has arrived, in milliseconds.
constexpr int kResizePollMs = 20;
/// @brief How long window_resize waits for the new size, in milliseconds.
constexpr int kResizeWaitMs = 2000;
/// @brief A size that hasn't changed for this long is final, even if it isn't the one asked
///        for (a minimum size, say), in milliseconds.
constexpr int kResizeStableMs = 100;
/// @brief Default time to let layouts settle after a resize, in milliseconds.
constexpr int kDefaultResizeSettleMs = 100;

/// @brief "WxH".
QString sizeText(const QSize &s)
{
    return QStringLiteral("%1x%2").arg(s.width()).arg(s.height());
}

/// @brief Why @p window may not have the size @p asked, as notes.
QStringList resizeNotes(const QWindow *window, const QObject *object, const QSize &asked)
{
    QStringList notes;
    if (window->windowStates() & (Qt::WindowMaximized | Qt::WindowFullScreen))
        notes << QStringLiteral("the window is maximized or full screen");
    // A widget's limits are its own properties; a QWindow's are on the window.
    const QSize minimum = object && object->property("minimumSize").isValid()
            ? object->property("minimumSize").toSize()
            : window->minimumSize();
    const QSize maximum = object && object->property("maximumSize").isValid()
            ? object->property("maximumSize").toSize()
            : window->maximumSize();
    if (asked.width() < minimum.width() || asked.height() < minimum.height())
        notes << QStringLiteral("smaller than its minimum size %1").arg(sizeText(minimum));
    if (asked.width() > maximum.width() || asked.height() > maximum.height())
        notes << QStringLiteral("larger than its maximum size %1").arg(sizeText(maximum));
    if (const QScreen *screen = window->screen()) {
        const QSize available = screen->availableSize();
        if (asked.width() > available.width() || asked.height() > available.height()) {
            notes << QStringLiteral("larger than the screen's available area %1")
                             .arg(sizeText(available));
        }
    }
    return notes;
}

/// @brief The reply to window_resize: the size before and after, and why it differs from @p asked.
QString resizeReply(QWindow *window, const QObject *object, const QSize &before, const QSize &asked)
{
    const QSize now = window->size();
    QString text = QStringLiteral("%1: %2 -> %3")
                           .arg(Gui::describeWindow(window), sizeText(before), sizeText(now));
    if (now == asked)
        return text;
    text += QStringLiteral("\nNote: asked for %1").arg(sizeText(asked));
    const QStringList notes = resizeNotes(window, object, asked);
    if (notes.isEmpty())
        return text + QStringLiteral(" (the window system may not allow it)");
    return text + QStringLiteral(": ") + notes.join(QStringLiteral("; "));
}

/// @brief One window_resize call waiting for its window to take the new size.
///
/// Polls until the window has the size asked for, or a size that has stayed
/// the same for kResizeStableMs (limits can give another one), or until
/// kResizeWaitMs; then waits settleMs for layouts and replies. Deletes itself.
class ResizeWait : public QObject
{
public:
    /// @brief Starts waiting; parented to the call's context.
    ResizeWait(ToolCall call, QWindow *window, QObject *object, QSize before, QSize asked,
               int settleMs)
        : QObject(call.context()),
          m_call(std::move(call)),
          m_window(window),
          m_object(object),
          m_before(before),
          m_asked(asked),
          m_last(before),
          m_settleMs(settleMs)
    {
        connect(&m_timer, &QTimer::timeout, this, &ResizeWait::poll);
        m_timer.start(kResizePollMs);
    }

private:
    /// @brief Checks the size; once it is final, waits for layouts and replies.
    void poll()
    {
        if (!m_window) {
            m_call.fail(QStringLiteral("The window closed while it was being resized."));
            deleteLater();
            return;
        }
        m_waited += kResizePollMs;
        const QSize now = m_window->size();
        m_stable = now == m_last ? m_stable + kResizePollMs : 0;
        m_last = now;
        const bool settledElsewhere = now != m_before && m_stable >= kResizeStableMs;
        if (now != m_asked && !settledElsewhere && m_waited < kResizeWaitMs)
            return;
        m_timer.stop();
        // Layouts and Qt Quick's polish run on later passes of the event loop.
        QTimer::singleShot(m_settleMs, this, [this] {
            if (m_window) {
                m_call.finish(ToolResult::text(resizeReply(m_window, m_object, m_before, m_asked)));
            } else {
                m_call.fail(QStringLiteral("The window closed while it was being resized."));
            }
            deleteLater();
        });
    }

    ToolCall m_call; ///< The call to answer.
    QPointer<QWindow> m_window; ///< The window being resized.
    QPointer<QObject> m_object; ///< Its widget or other object, if any.
    QSize m_before; ///< Its size before.
    QSize m_asked; ///< The size asked for.
    QSize m_last; ///< The size at the last poll.
    int m_settleMs; ///< Time to let layouts settle once the size is final.
    int m_waited = 0; ///< Time waited so far.
    int m_stable = 0; ///< How long the size has stayed m_last.
    QTimer m_timer; ///< The poll timer.
};

/// @brief The window_resize tool: resize, wait for the size to arrive, then let layouts settle.
void windowResize(const ToolCall &call)
{
    const QJsonObject args = call.arguments();
    const auto found = Gui::findWindow(args.value(QStringLiteral("window")).toString());
    if (!found) {
        call.fail(found.error().message);
        return;
    }
    QWindow *window = *found;
    if (!args.contains(QStringLiteral("width")) && !args.contains(QStringLiteral("height"))) {
        call.fail(QStringLiteral("Give width, height or both."));
        return;
    }
    const QSize before = window->size();
    const QSize asked(args.value(QStringLiteral("width")).toInt(before.width()),
                      args.value(QStringLiteral("height")).toInt(before.height()));
    if (asked.width() <= 0 || asked.height() <= 0) {
        call.fail(QStringLiteral("width and height must be positive."));
        return;
    }
    // A widget's window must be resized through the widget, or the widget
    // keeps its old geometry; QWidget has a writable size property, QWindow doesn't.
    // objectForWindow() is the window itself when no integration has an object for it, and
    // setProperty() on a property the object doesn't declare would add a dynamic one.
    QObject *object = Gui::objectForWindow(window);
    if (object == window || object->metaObject()->indexOfProperty("size") < 0)
        object = nullptr;
    if (!object || !object->setProperty("size", asked))
        window->resize(asked);
    const int settle =
            qBound(0, args.value(QStringLiteral("settleMs")).toInt(kDefaultResizeSettleMs), 10000);
    new ResizeWait(call, window, object, before, asked, settle);
}

/// @brief Registers window_resize.
void installWindowResize(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("window_resize");
    def.title = QStringLiteral("Resize window");
    def.description = QStringLiteral(
            "Resize a top-level window, wait for its layouts to settle, and reply with the "
            "size before and after: to check the UI at other sizes (then layout_explain or "
            "window_screenshot).");
    def.inputSchema = Schema::object({
            { QStringLiteral("window"),
              Schema::property(JsonType::String, QStringLiteral("Window.")) },
            { QStringLiteral("width"),
              Schema::property(JsonType::Integer, QStringLiteral("New width.")) },
            { QStringLiteral("height"),
              Schema::property(JsonType::Integer, QStringLiteral("New height.")) },
            { QStringLiteral("settleMs"),
              Schema::property(JsonType::Integer,
                               QStringLiteral("Time in ms to let layouts settle.")) },
    });
    server.addAsyncTool(def, windowResize);
}

// --- object_at -----------------------------------------------------------

/// @brief The object_at tool.
ToolResult objectAt(const QJsonObject &args)
{
    const auto found = Gui::findWindow(args.value(QStringLiteral("window")).toString());
    if (!found)
        return ToolResult::error(found.error().message);
    QWindow *window = *found;
    const QPointF pos(args.value(QStringLiteral("x")).toDouble(),
                      args.value(QStringLiteral("y")).toDouble());
    // Outside, the window itself would answer, as if hit (design 0066).
    // The window's pixels run from 0 to width and height, those excluded.
    if (pos.x() < 0 || pos.y() < 0 || pos.x() >= window->width() || pos.y() >= window->height()) {
        return ToolResult::error(Input::outsideWindow(window, pos));
    }
    const QList<QObject *> hits = Gui::Detail::hitsAt(window, pos);
    QObject *o = hits.isEmpty() ? nullptr : hits.constLast();
    if (!o) {
        return ToolResult::text(QStringLiteral("Nothing found at (%1, %2) in %3")
                                        .arg(pos.x())
                                        .arg(pos.y())
                                        .arg(Gui::describeWindow(window)));
    }
    QStringList lines{ describe(o) };
    // Up through QObject parents, and a stand-in's owner (design 0052).
    const auto up = [](const QObject *x) -> const QObject * {
        return x->parent() ? x->parent() : ObjectTree::standInParent(x);
    };
    // At the top of a scene drawn inside another object, such as a QQuickWidget's root
    // item, on through that object and its own ancestors (design 0065).
    qsizetype level = hits.size() - 1;
    for (const QObject *p = up(o); lines.size() < 30;) {
        if (!p) {
            if (--level < 0)
                break;
            p = hits.at(level);
        }
        lines << QStringLiteral("  in ") + describe(p);
        p = up(p);
    }
    if (const auto where = Gui::objectGeometry(o)) {
        const QRectF r = where->rect;
        lines.insert(1,
                     QStringLiteral("  geometry in window: %1,%2 %3x%4")
                             .arg(r.x())
                             .arg(r.y())
                             .arg(r.width())
                             .arg(r.height()));
    }
    // Other things under the point that an integration lists, such as the items of a
    // Graphics View below the topmost (design 0052).
    constexpr qsizetype kMaxOthers = 5;
    QStringList others;
    for (const QObject *other : Gui::objectsAt(window, pos)) {
        if (other == o || others.size() == kMaxOthers)
            continue;
        others << QStringLiteral("  also under it: ") + describe(other);
    }
    lines << others;
    return ToolResult::text(lines.join(QLatin1Char('\n')));
}

/// @brief Registers object_at.
void installObjectAt(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("object_at");
    def.title = QStringLiteral("Object at point");
    def.description = QStringLiteral(
            "The deepest widget or Qt Quick item at a window coordinate, with its ancestors.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("window"),
                      Schema::property(JsonType::String, QStringLiteral("Window.")) },
                    { QStringLiteral("x"),
                      Schema::property(JsonType::Number,
                                       QStringLiteral("X in window coordinates.")) },
                    { QStringLiteral("y"),
                      Schema::property(JsonType::Number,
                                       QStringLiteral("Y in window coordinates.")) },
            },
            { QStringLiteral("x"), QStringLiteral("y") });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, objectAt);
}

// --- layout_explain ---------------------------------------------------------

/// @brief The layout_explain tool: the integration's layout facts, notes first.
ToolResult objectLayout(const QJsonObject &args)
{
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found)
        return ToolResult::error(found.error().message);
    QObject *o = *found;
    const auto info = Gui::layoutInfo(o);
    if (!info) {
        return ToolResult::error(
                QStringLiteral("%1 is not a widget or Qt Quick item").arg(describe(o)));
    }
    QJsonObject result = *info;
    if (!result.contains(QStringLiteral("object")))
        result.insert(QStringLiteral("object"), describe(o));
    // The findings first, where a model reads them before the numbers.
    QStringList findings;
    for (const auto &n : info->value(QStringLiteral("notes")).toArray())
        findings << n.toString();
    return ToolResult::structured(result).setMessage(findings.join(QLatin1Char('\n')));
}

/// @brief Registers layout_explain.
void installObjectLayout(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("layout_explain");
    def.title = QStringLiteral("Layout of an object");
    def.description = QStringLiteral(
            "Why a widget or Qt Quick item has its size and place: why it is too small, cut "
            "off, hidden or overlapped.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
            },
            { QStringLiteral("object") });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, objectLayout);
}

/// @brief Whether @p server already has a LogEventSource.
bool hasLogSource(const Server &server)
{
    const auto sources = server.eventSources();
    return std::any_of(sources.cbegin(), sources.cend(), [](const EventSource *s) {
        return qobject_cast<const LogEventSource *>(s) != nullptr;
    });
}

} // namespace

void installWindowTools(Server &server)
{
    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral("Use window_list to see the application's windows and window_screenshot "
                           "to look at "
                           "them. Tools that take a window accept a window id from window_list, a "
                           "title or an "
                           "objectName, and default to the focused window (else the main one). "
                           "Coordinates are "
                           "logical pixels from the top-left corner of the window's content."),
            ToolProfile::Observe);
    ServerPrivate::get(&server)->moreAppInfo = moreAppInfo;
    // Core's installStateTools() registers it too; installWindowTools() did before 0156.
    ServerPrivate::installAppInfo(server);
    installListWindows(server);
    installWindowResize(server);
    installScreenshot(server);
    installObjectAt(server);
    installObjectLayout(server);
    installLayoutOverflow(server);
    installHandoverTool(server);
}

void installStandardTools(Server &server)
{
    // Native file and colour dialogs are outside Qt, where no tool can reach them.
    if (qEnvironmentVariableIntValue("SONDE_NON_NATIVE_DIALOGS") != 0) {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        qInfo("Sonde: SONDE_NON_NATIVE_DIALOGS is set; using Qt's own dialogs instead of the "
              "platform's");
    }
    const auto sources = server.eventSources();
    if (std::none_of(sources.cbegin(), sources.cend(), [](const EventSource *s) {
            return qobject_cast<const StallEventSource *>(s) != nullptr;
        })) {
        auto *stalls = new StallEventSource(std::chrono::milliseconds(250), &server);
        stalls->setBackgroundCheck(
                [] { return QGuiApplication::applicationState() != Qt::ApplicationActive; });
        server.addEventSource(stalls);
    }
    // Where keyboard focus goes, and why (design 0053).
    if (std::none_of(sources.cbegin(), sources.cend(), [](const EventSource *s) {
            return qobject_cast<const FocusEventSource *>(s) != nullptr;
        })) {
        server.addEventSource(new FocusEventSource(&server));
    }
    // Which windows come and go, and by which code (design 0151).
    if (std::none_of(sources.cbegin(), sources.cend(), [](const EventSource *s) {
            return qobject_cast<const WindowEventSource *>(s) != nullptr;
        })) {
        server.addEventSource(new WindowEventSource(&server));
    }
    if (!hasLogSource(server)) {
        auto *log = new LogEventSource(&server);
        if (log->isActive()) {
            server.addEventSource(log);
        } else {
            delete log;
        }
    }
    installIntrospectionTools(server);
    installWindowTools(server);
    installInputTools(server);
    installActionTools(server);
    installModelTools(server);
}

} // namespace Sonde
