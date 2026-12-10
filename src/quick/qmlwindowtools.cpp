/// @file qmlwindowtools.cpp
/// @brief The ui_open / ui_close tools, and the QML template library tools (design 0023).

#include "instance_p.h"
#include "qmltemplates_p.h"
#include "quickintegration_p.h"
#include "server_p.h"
#include "threadcheck_p.h"

#include <sonde/eventsource.h>
#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>
#include <sonde/qmlwindowtools.h>
#include <sonde/schema.h>

#include <QtCore/QBuffer>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QMetaProperty>
#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtCore/QThread>
#include <QtGui/QImage>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlContext>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

namespace Sonde {

using namespace ObjectTree;
using namespace QmlTemplates;

namespace {

/// @brief Most windows ui_open keeps open at once.
constexpr int kMaxWindows = 16;
/// @brief Size of a window whose QML gives none.
constexpr QSize kDefaultSize(400, 300);
/// @brief Smallest and largest window edge the tool accepts, in logical pixels.
constexpr int kMinEdge = 50;
constexpr int kMaxEdge = 4096; ///< See kMinEdge.
/// @brief Dynamic property that marks the windows this tool created (window_list shows it).
constexpr const char *kMarker = "sondeCreatedWindow";
/// @brief How long ui_open waits for the user to answer a trust request.
constexpr int kTrustAnswerMs = 2 * 60 * 1000;
/// @brief Most trust requests for one call (each can find files the last one hid).
constexpr int kMaxTrustRounds = 8;

/// @brief The `sonde` object of every window's context: re-emits Sonde's events for QML.
///
/// `Connections { target: sonde; function onEvent(e) { ... } }` receives each
/// event as it is emitted, as the same object event_read returns (with
/// sequence 0: the server numbers events after this signal).
class QmlEventBridge : public QObject
{
    Q_OBJECT
public:
    /// @brief Creates the bridge as a child of @p parent.
    explicit QmlEventBridge(QObject *parent) : QObject(parent) { }

    // The event() signal would otherwise hide QObject::event(QEvent *)
    // (-Woverloaded-virtual); QML's onEvent handler needs the signal's name.
    using QObject::event;

    /// @brief Starts re-emitting the events of every source in @p sources not followed yet.
    void follow(const QList<EventSource *> &sources)
    {
        for (EventSource *source : sources) {
            if (m_followed.contains(source))
                continue;
            m_followed.insert(source);
            connect(source, &EventSource::eventOccurred, this,
                    [this](const Sonde::Event &e) { Q_EMIT event(e.toJson().toVariantMap()); });
            connect(source, &QObject::destroyed, this,
                    [this, source] { m_followed.remove(source); });
        }
    }

Q_SIGNALS:
    /// @brief An event happened: {source, level, category, message, data, time, ...}.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names it _t1
    void event(const QVariantMap &event);

private:
    QSet<const QObject *> m_followed; ///< Sources already connected (compared by address only).
};

/// @brief A window's own `sonde` object: Sonde's events, the window's settings and objects,
///        and what QML can't find out by itself about objects and values (design 0034).
class QmlWindowApi : public QObject
{
    Q_OBJECT
    /// @brief The window's settings: a template's defaults, with the call's params applied.
    Q_PROPERTY(QVariantMap params READ params CONSTANT)
    /// @brief The objects the window was given, by name (null for an optional one not found,
    ///        or one deleted since).
    Q_PROPERTY(QVariantMap objects READ objects NOTIFY objectsChanged)
public:
    /// @brief The window's settings and objects; @p visualiser finds a value visualiser by type
    ///        name. Re-emits @p bridge's events. A child of @p parent (the window's context).
    QmlWindowApi(const QmlEventBridge *bridge, Server *server, QVariantMap params,
                 QVariantMap objects, std::function<QUrl(const QString &)> visualiser,
                 QObject *parent)
        : QObject(parent),
          m_server(server),
          m_params(std::move(params)),
          m_objects(std::move(objects)),
          m_visualiser(std::move(visualiser))
    {
        // An object deleted while the window is open becomes null, as its context
        // property does: the map would hand QML a dangling pointer otherwise.
        for (auto it = m_objects.cbegin(); it != m_objects.cend(); ++it) {
            if (const auto *o = it->value<QObject *>()) {
                connect(o, &QObject::destroyed, this, [this, name = it.key()] {
                    m_objects.insert(name, QVariant::fromValue<QObject *>(nullptr));
                    Q_EMIT objectsChanged();
                });
            }
        }
        // qOverload: `using QObject::event` makes both names overloaded.
        connect(bridge, qOverload<const QVariantMap &>(&QmlEventBridge::event), this,
                qOverload<const QVariantMap &>(&QmlWindowApi::event));
    }

    // The event() signal would otherwise hide QObject::event(QEvent *) (-Woverloaded-virtual).
    using QObject::event;

    /// @brief See the params property.
    QVariantMap params() const { return m_params; }
    /// @brief See the objects property.
    QVariantMap objects() const { return m_objects; }

    /// @brief The events of the last @p seconds in the buffer, oldest first, each as event()
    ///        gives one.
    Q_INVOKABLE QVariantList recentEvents(int seconds) const
    {
        constexpr int kMostEvents = 2000;
        const QDateTime since = QDateTime::currentDateTime().addSecs(-qMax(0, seconds));
        QVariantList out;
        const QList<Event> events =
                ServerPrivate::get(m_server)->queryEvents(EventFilter(), kMostEvents, true);
        for (const Event &e : events) {
            if (e.timestamp >= since)
                out << e.toJson().toVariantMap();
        }
        return out;
    }

    /// @brief @p object's class chain, the most derived first, and each class's own
    ///        properties: {className, classes: [{name, properties: [{name, type, writable,
    ///        notifies}]}]}. An object that stands for another, such as sonde-viewer's
    ///        mirrors of an application's objects (design 0071), gives its own answer from
    ///        an invokable sondeDescribe().
    Q_INVOKABLE QVariantMap describe(QObject *object) const
    {
        if (!object)
            return { };
        if (object->metaObject()->indexOfMethod("sondeDescribe()") >= 0) {
            QVariantMap own;
            if (QMetaObject::invokeMethod(object, "sondeDescribe", Qt::DirectConnection,
                                          Q_RETURN_ARG(QVariantMap, own))) {
                return own;
            }
        }
        QVariantList classes;
        for (const QMetaObject *mo = object->metaObject(); mo; mo = mo->superClass()) {
            QVariantList properties;
            for (int i = mo->propertyOffset(); i < mo->propertyCount(); ++i) {
                const QMetaProperty p = mo->property(i);
                properties << QVariantMap{
                    { QStringLiteral("name"), QString::fromLatin1(p.name()) },
                    { QStringLiteral("type"), QString::fromLatin1(p.typeName()) },
                    { QStringLiteral("writable"), p.isWritable() },
                    { QStringLiteral("notifies"), p.hasNotifySignal() }
                };
            }
            classes << QVariantMap{ { QStringLiteral("name"),
                                      QString::fromLatin1(mo->className()) },
                                    { QStringLiteral("properties"), properties } };
        }
        return { { QStringLiteral("className"),
                   QString::fromLatin1(object->metaObject()->className()) },
                 { QStringLiteral("classes"), classes } };
    }

    /// @brief The properties @p names of @p object: {name: {value, text, typeName}}, with
    ///        text as object_inspect gives it. A name it hasn't is left out.
    Q_INVOKABLE QVariantMap read(QObject *object, const QStringList &names) const
    {
        QVariantMap out;
        if (!object)
            return out;
        const QMetaObject *mo = object->metaObject();
        for (const QString &name : names) {
            const int index = mo->indexOfProperty(name.toLatin1().constData());
            if (index < 0)
                continue;
            out.insert(name, describeValue(mo->property(index).read(object)));
        }
        return out;
    }

    /// @brief What @p value is: {value, text, typeName}, and for an image a small "imageUrl".
    Q_INVOKABLE QVariantMap describeValue(const QVariant &value) const
    {
        QVariantMap out{ { QStringLiteral("value"), value },
                         { QStringLiteral("text"), jsonText(ObjectTree::variantToJson(value)) },
                         { QStringLiteral("typeName"), QString::fromLatin1(value.typeName()) } };
        if (value.metaType() == QMetaType::fromType<QImage>())
            out.insert(QStringLiteral("imageUrl"), imageUrl(value.value<QImage>()));
        return out;
    }

    /// @brief The model of @p object: itself if it is one, else the model of the view it is.
    ///
    /// The application's: QML takes an object a method returns as its own unless its
    /// ownership was set, and would delete a model without a parent once unused. Even in a
    /// QVariant. Setting it holds in the application's own QML too, which no longer takes
    /// such a model as its own either; one QML took already (JavaScriptOwnership) is left.
    Q_INVOKABLE QObject *model(QObject *object) const
    {
        // An object that stands for another (sonde-viewer's mirrors, design 0071) gives a
        // model of its own, with the roles the window shows ('roles' in its params).
        if (object && object->metaObject()->indexOfMethod("sondeModel(QStringList)") >= 0) {
            QObject *own = nullptr;
            const QStringList roles = m_params.value(QStringLiteral("roles")).toStringList();
            if (QMetaObject::invokeMethod(object, "sondeModel", Qt::DirectConnection,
                                          Q_RETURN_ARG(QObject *, own),
                                          Q_ARG(QStringList, roles))) {
                if (own)
                    QJSEngine::setObjectOwnership(own, QJSEngine::CppOwnership);
                return own;
            }
        }
        QObject *m = Gui::modelFor(object);
        if (m && QJSEngine::objectOwnership(m) == QJSEngine::CppOwnership)
            QJSEngine::setObjectOwnership(m, QJSEngine::CppOwnership); // set, so it stays
        return m;
    }

    /// @brief The value visualiser for values of type @p typeName, or an empty URL: the first
    ///        components/values/\<type\>.qml in the libraries, in their usual order.
    Q_INVOKABLE QUrl visualiser(const QString &typeName) const
    {
        const auto cached = m_visualisers.constFind(typeName);
        if (cached != m_visualisers.constEnd())
            return *cached;
        const QUrl url = m_visualiser(typeName);
        m_visualisers.insert(typeName, url);
        return url;
    }

Q_SIGNALS:
    /// @brief An event happened: {source, level, category, message, data, time, ...}.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names it _t1
    void event(const QVariantMap &event);
    /// @brief An object of the objects property was deleted.
    void objectsChanged();

private:
    /// @brief @p image, at most 128 pixels on a side, as a PNG data URL.
    static QString imageUrl(const QImage &image)
    {
        constexpr int kEdge = 128;
        if (image.isNull())
            return { };
        const QImage small = image.width() > kEdge || image.height() > kEdge
                ? image.scaled(kEdge, kEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                : image;
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        small.save(&buffer, "PNG");
        return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
    }

    Server *m_server; ///< Whose event buffer recentEvents() reads.
    QVariantMap m_params; ///< See the params property.
    QVariantMap m_objects; ///< See the objects property.
    std::function<QUrl(const QString &)> m_visualiser; ///< Finds a value visualiser.
    mutable QHash<QString, QUrl> m_visualisers; ///< Visualisers found, by type name.
};

/// @brief One window opened by ui_open.
struct OpenWindow
{
    QPointer<QQuickWindow> window; ///< The window (for an Item root, one we made around it).
    QPointer<QQmlContext> context; ///< Its context, holding the objects it was given.
    QStringList objects; ///< "name = object" lines, for the reply.
};

/// @brief An object to give a window, and whether its spec is a template's default.
struct WindowObject
{
    ObjectSlot slot; ///< Name, spec and whether it may be missing.
    bool fromTemplate = false; ///< Whether the spec is the template header's default.
};

/// @brief What to create a window from.
struct QmlSource
{
    QString text; ///< QML text (ui_open's 'qml'); null for a file.
    QUrl url; ///< The text's made-up URL, or the template's file.
    QString defaultTitle; ///< Title when neither the call nor the QML gives one.
    QStringList notes; ///< Extra lines for the reply.
};

/// @brief "line:column: message" for each error.
QStringList errorLines(const QList<QQmlError> &errors)
{
    QStringList lines;
    for (const QQmlError &e : errors) {
        const QString file =
                e.url().isLocalFile() ? e.url().fileName() + QLatin1Char(':') : QString();
        lines << QStringLiteral("%1%2:%3: %4")
                         .arg(file)
                         .arg(e.line())
                         .arg(e.column())
                         .arg(e.description());
    }
    return lines;
}

/// @brief A note for QML errors that may name an application object, or an empty string.
///
/// ui_open's windows have an engine of their own (design 0023), so the application's context
/// properties are not defined there, and a singleton registered with
/// qmlRegisterSingletonInstance() is an empty type whose properties are undefined.
QString objectsHint(const QStringList &errors)
{
    for (const QString &e : errors) {
        if (e.contains(QLatin1String("is not defined"))
            || (e.contains(QLatin1String("Cannot read property"))
                && (e.contains(QLatin1String("of undefined"))
                    || e.contains(QLatin1String("of null"))))) {
            return QStringLiteral(
                    "If that is an application object (a context property or singleton): "
                    "these windows have an engine of their own, so pass it in 'objects'.");
        }
    }
    return { };
}

/// @brief The windows ui_open opened, their engine, and the tools' logic.
class QmlWindows : public QObject
{
public:
    /// @brief State for @p server's tools (a child of the server).
    explicit QmlWindows(Server *server)
        : QObject(server),
          m_server(server),
          m_bridge(new QmlEventBridge(this)),
          m_trust(new QmlTemplateTrust(server))
    {
        m_trust->setObjectName(QStringLiteral("sondeTemplateTrust"));
        // Event sources added after a window opened reach `sonde` too: the server has no
        // signal for new sources, so look for them once a second while windows are open.
        m_followTimer.setInterval(1000);
        connect(&m_followTimer, &QTimer::timeout, this, [this] {
            if (m_windows.isEmpty()) {
                m_followTimer.stop();
            } else {
                m_bridge->follow(m_server->eventSources());
            }
        });
    }

    /// @brief Closes every window before the engine (a child) goes.
    ~QmlWindows() override
    {
        for (const OpenWindow &w : std::as_const(m_windows))
            destroy(w);
        if (m_engine)
            m_engine->removeUrlInterceptor(&m_guard);
    }
    Q_DISABLE_COPY_MOVE(QmlWindows)

    /// @brief What the template tools need: compiling as a file would, and clearing the cache.
    TemplateEngine templateEngine()
    {
        return { [this](const QByteArray &data, const QString &path, QString *error) {
                    return compiles(data, path, error);
                },
                 [this] { clearCache(); } };
    }

    /// @brief The object that asks the application's user for trust.
    QmlTemplateTrust *trust() const { return m_trust; }

    /// @brief The ui_open tool.
    void open(const ToolCall &call)
    {
        const QJsonObject args = call.arguments();
        const bool hasQml = args.contains(QStringLiteral("qml"));
        if (hasQml == args.contains(QStringLiteral("template"))) {
            call.fail(QStringLiteral("Give either 'qml' (QML text) or 'template' (a name from "
                                     "ui_template_list)"));
            return;
        }
        if (!hasQml) {
            openTemplate(call, 0);
            return;
        }
        QString error;
        const std::optional<QList<WindowObject>> objects =
                windowObjects(args.value(QStringLiteral("objects")).toObject(), { }, &error);
        if (!objects) {
            call.fail(error);
            return;
        }
        QmlSource source;
        source.text = args.value(QStringLiteral("qml")).toString();
        source.url = QUrl(QStringLiteral("ui_open-%1.qml").arg(m_created + 1));
        source.defaultTitle = QStringLiteral("Sonde window %1").arg(m_created + 1);
        const std::optional<QJsonObject> params =
                windowParams(nullptr, args.value(QStringLiteral("params")).toObject(), &error);
        // Text can still load library files by path; those are checked like a template's.
        m_guard.begin(locate());
        QList<TrustFile> untrusted;
        // Without a header, windowParams() gives the call's params as they are.
        const ToolResult result =
                openWindow(args, source, *objects, params.value_or(QJsonObject()), &untrusted);
        if (untrusted.isEmpty()) {
            call.finish(result);
        } else {
            call.fail(untrustedReply(QStringLiteral("(QML text)"), untrusted, locate()));
        }
    }

    /// @brief The ui_close tool.
    ToolResult close(const QJsonObject &args)
    {
        if (args.value(QStringLiteral("all")).toBool()) {
            const qsizetype n = m_windows.size();
            for (const OpenWindow &w : std::exchange(m_windows, { }))
                destroy(w);
            return ToolResult::text(QStringLiteral("Closed %1 window(s)").arg(n));
        }
        if (!args.contains(QStringLiteral("window"))) {
            return ToolResult::error(
                    QStringLiteral("Give 'window' (the id ui_open returned) or 'all': true"));
        }
        QString error;
        const qsizetype i = indexOf(args.value(QStringLiteral("window")).toString(), &error);
        if (i < 0)
            return ToolResult::error(error);
        const OpenWindow w = m_windows.takeAt(i);
        const QString what = Gui::describeWindow(w.window);
        destroy(w);
        return ToolResult::text(QStringLiteral("Closed %1").arg(what));
    }

private:
    /// @brief The engine the windows run in, created on first use, with the library guard.
    QQmlEngine *engine()
    {
        if (!m_engine) {
            m_engine = new QQmlEngine(this);
            m_engine->addUrlInterceptor(&m_guard);
        }
        return m_engine;
    }

    /// @brief Forgets compiled QML, so the next load reads the files (and checks them) again.
    void clearCache()
    {
        if (m_engine)
            m_engine->clearComponentCache();
    }

    /// @brief Compiles @p data as the file @p path would be, without creating it.
    bool compiles(const QByteArray &data, const QString &path, QString *error)
    {
        // Compiling runs no QML code, but resolving an import can load a C++ plugin that a
        // qmldir names: the guard stays on, and an untrusted import refuses the save, as it
        // would refuse opening (design 0092).
        const Locations where = locate();
        m_guard.begin(where);
        m_guard.allow(path);
        clearCache();
        QQmlComponent component(engine());
        component.setData(data, QUrl::fromLocalFile(path));
        const QList<TrustFile> untrusted = m_guard.untrusted();
        m_guard.begin(where); // no longer passes the path
        clearCache();
        if (!untrusted.isEmpty()) {
            *error = untrustedReply(QFileInfo(path).completeBaseName(), untrusted, where);
            return false;
        }
        if (component.isLoading()) {
            *error = QStringLiteral("it loads something asynchronously (a network import?)");
            return false;
        }
        if (component.isError()) {
            *error = QStringLiteral("the QML has errors:\n")
                    + errorLines(component.errors()).join(u'\n');
            return false;
        }
        return true;
    }

    /// @brief ui_open with a template; @p round counts the trust requests so far.
    void openTemplate(const ToolCall &call, int round)
    {
        const QJsonObject args = call.arguments();
        const QString name = args.value(QStringLiteral("template")).toString();
        QString error;
        if (!checkName(name, false, &error)) {
            call.fail(error);
            return;
        }
        const Locations where = locate();
        const std::optional<LibraryFile> found = findTemplate(where, name);
        if (!found) {
            call.fail(QStringLiteral("No template '%1' (ui_template_list lists them)").arg(name));
            return;
        }
        if (!found->header) {
            call.fail(QStringLiteral("Template '%1' has a broken header: %2")
                              .arg(name, found->headerError));
            return;
        }
        const std::optional<QList<WindowObject>> objects = windowObjects(
                args.value(QStringLiteral("objects")).toObject(), found->header->objects, &error);
        if (!objects) {
            call.fail(error);
            return;
        }
        const std::optional<QJsonObject> params = windowParams(
                &*found->header, args.value(QStringLiteral("params")).toObject(), &error);
        if (!params) {
            call.fail(error);
            return;
        }
        QmlSource source;
        source.url = found->url();
        source.defaultTitle = name;
        source.notes << QStringLiteral("Template: %1 (%2 library, %3)")
                                .arg(name, found->libraryLabel(), found->path);
        if (round > 0)
            source.notes << QStringLiteral("The user trusted it when the application asked.");
        const QString writtenFor = found->header->writtenFor;
        if (!writtenFor.isEmpty() && writtenFor != m_server->serverName()) {
            source.notes << QStringLiteral("It was written for %1, not %2: check that it shows "
                                           "what you expect.")
                                    .arg(writtenFor, m_server->serverName());
        }

        // Check the template itself before the engine reads it; its imports are checked
        // by the guard as the engine loads them.
        m_guard.begin(where);
        QList<TrustFile> untrusted;
        ToolResult result;
        // A compiled-in template is trusted like the application's code (design 0034).
        if (!found->compiled.isEmpty() || m_guard.check(found->path)) {
            result = openWindow(args, source, *objects, *params, &untrusted);
        } else {
            untrusted = m_guard.untrusted();
        }
        if (untrusted.isEmpty()) {
            call.finish(result);
        } else {
            askForTrust(call, untrusted, round);
        }
    }

    /// @brief Asks the application's user to trust @p files, or refuses the call.
    void askForTrust(const ToolCall &call, const QList<TrustFile> &files, int round)
    {
        const QString name = call.arguments().value(QStringLiteral("template")).toString();
        const Locations where = locate();
        if (round >= kMaxTrustRounds || !m_trust->hasApproval()) {
            call.fail(untrustedReply(name, files, where));
            return;
        }
        const QPointer<QmlWindows> self(this);
        // This round's deadline, stopped when it is answered: a later round, which asks
        // about the components, gets its own (design 0092).
        auto *deadline = new QTimer(call.context());
        deadline->setSingleShot(true);
        const TrustRequest request = TrustRequestPrivate::create(
                name, files,
                [self, call, files, where, round,
                 deadline = QPointer<QTimer>(deadline)](bool granted, TrustScope scope) {
                    if (deadline)
                        deadline->stop();
                    if (!self || call.isFinished())
                        return;
                    if (!granted) {
                        call.fail(QStringLiteral("The user declined to trust the files of "
                                                 "template '%1'")
                                          .arg(call.arguments()
                                                       .value(QStringLiteral("template"))
                                                       .toString()));
                        return;
                    }
                    QString error;
                    if (!TrustStore(where.trustFile)
                                 .trust(trusted(files), scope == TrustScope::Everywhere,
                                        where.scopeKey(), QStringLiteral("app"), &error)) {
                        call.fail(error);
                        return;
                    }
                    self->openTemplate(call, round + 1);
                });
        QObject::connect(deadline, &QTimer::timeout, deadline, [call, request] {
            TrustRequestPrivate::expire(request);
            call.fail(QStringLiteral("The application asked the user to trust the template, and "
                                     "they didn't answer within %1 minutes")
                              .arg(kTrustAnswerMs / 60000));
        });
        deadline->start(kTrustAnswerMs);
        call.onCancelled([request] { TrustRequestPrivate::expire(request); });
        TrustRequestPrivate::ask(m_trust, request);
    }

    /// @brief The objects to give a window: @p defaults (a template's), replaced or added
    ///        to by the call's @p objects. Nothing, with @p error set, if one is invalid.
    static std::optional<QList<WindowObject>>
    windowObjects(const QJsonObject &objects, const QList<ObjectSlot> &defaults, QString *error)
    {
        QList<WindowObject> result;
        for (const ObjectSlot &slot : defaults)
            result << WindowObject{ slot, true };
        for (auto it = objects.begin(); it != objects.end(); ++it) {
            if (!isObjectName(it.key())) {
                *error = QStringLiteral("'%1' can't be a name in QML: use a lower-case identifier "
                                        "other than 'sonde'")
                                 .arg(it.key());
                return std::nullopt;
            }
            if (!it.value().isString()) {
                *error = QStringLiteral("objects.%1 must be an object spec (a string)")
                                 .arg(it.key());
                return std::nullopt;
            }
            // A spec the caller gives is meant to be found, even for an optional object.
            const WindowObject given{ ObjectSlot{ it.key(), it.value().toString(), false }, false };
            const auto same = std::find_if(result.begin(), result.end(),
                                           [&](const auto &o) { return o.slot.name == it.key(); });
            if (same == result.end()) {
                result << given;
            } else {
                *same = given;
            }
        }
        return result;
    }

    /// @brief Makes @p objects context properties of @p w; optional ones not found are null
    ///        and listed in @p missing. @return A failure if a required one isn't found.
    static Expected<void> addObjects(const QList<WindowObject> &objects, OpenWindow *w,
                                     QStringList *missing, QVariantMap *byName)
    {
        for (const WindowObject &o : objects) {
            const auto found = find(o.slot.spec);
            if (!found && !o.slot.optional) {
                QString error =
                        QStringLiteral("objects.%1: %2").arg(o.slot.name, found.error().message);
                if (o.fromTemplate) {
                    error += QStringLiteral(". That is the template's default, which may be "
                                            "out of date: pass objects.%1 to name the object")
                                     .arg(o.slot.name);
                }
                return failure(error);
            }
            if (found && (*found)->thread() != QThread::currentThread()) {
                // The window's bindings would read it from the main thread (design 0059).
                return failure(QStringLiteral("objects.%1: %2: a window can only use objects of "
                                              "the main thread")
                                       .arg(o.slot.name, describe(*found)));
            }
            byName->insert(o.slot.name, QVariant::fromValue<QObject *>(found ? *found : nullptr));
            if (found) {
                w->context->setContextProperty(o.slot.name, *found);
                w->objects << QStringLiteral("%1 = %2").arg(o.slot.name, describe(*found));
            } else {
                w->context->setContextProperty(o.slot.name,
                                               QVariant::fromValue<QObject *>(nullptr));
                *missing << QStringLiteral("%1 (%2)").arg(o.slot.name, o.slot.spec);
            }
        }
        return { };
    }

    /// @brief Creates and shows a window from @p source. If a library file it loads isn't
    ///        trusted, creates nothing and returns those files in @p untrusted.
    ToolResult openWindow(const QJsonObject &args, const QmlSource &source,
                          const QList<WindowObject> &objects, const QJsonObject &params,
                          QList<TrustFile> *untrusted)
    {
        QString error;
        const qsizetype replaced = replacedIndex(args, &error);
        if (!error.isEmpty())
            return ToolResult::error(error);
        if (replaced < 0 && m_windows.size() >= kMaxWindows) {
            return ToolResult::error(
                    QStringLiteral("Too many windows open (limit %1); close some with ui_close")
                            .arg(kMaxWindows));
        }
        OpenWindow w;
        w.context = new QQmlContext(engine()->rootContext(), this);
        QStringList missing;
        QVariantMap byName;
        if (const auto added = addObjects(objects, &w, &missing, &byName); !added) {
            delete w.context;
            return ToolResult::error(added.error().message);
        }
        m_bridge->follow(m_server->eventSources());
        m_followTimer.start();
        // Each window its own `sonde`: the same events, its own settings and objects.
        auto *api = new QmlWindowApi(
                m_bridge, m_server, params.toVariantMap(), byName,
                [this](const QString &typeName) { return findVisualiser(typeName); }, w.context);
        w.context->setContextProperty(QStringLiteral("sonde"), api);

        QStringList warnings;
        const auto collect = connect(
                engine(), &QQmlEngine::warnings, this,
                [&warnings](const QList<QQmlError> &list) { warnings << errorLines(list); });
        QObject *root = create(source, w.context, &error);
        disconnect(collect);
        *untrusted = m_guard.untrusted();
        if (!untrusted->isEmpty() || !root) {
            delete root;
            delete w.context;
            return ToolResult::error(error);
        }
        w.window = windowFor(root);
        if (replaced >= 0)
            destroy(m_windows.takeAt(replaced));
        show(w.window, args, source.defaultTitle);
        m_windows << w;
        QStringList notes = source.notes;
        if (!missing.isEmpty()) {
            notes << QStringLiteral("Not found, so null: ") + missing.join(QStringLiteral("; "));
        }
        return reply(w, notes, warnings);
    }

    /// @brief The index of the window named by @p spec (id, title or objectName) among ours, or -1 with @p error set.
    qsizetype indexOf(const QString &spec, QString *error) const
    {
        // A window id, title or objectName, as the other tools' "window" argument.
        const auto found = Gui::findWindow(spec);
        if (!found) {
            *error = found.error().message;
            return -1;
        }
        const QObject *o = *found;
        for (qsizetype i = 0; i < m_windows.size(); ++i) {
            if (m_windows.at(i).window == o)
                return i;
        }
        QStringList ours;
        for (const OpenWindow &w : m_windows)
            ours << Gui::describeWindow(w.window);
        *error = QStringLiteral("%1 was not opened by ui_open. Windows it opened: %2")
                         .arg(describe(o),
                              ours.isEmpty() ? QStringLiteral("none")
                                             : ours.join(QStringLiteral("; ")));
        return -1;
    }

    /// @brief The index of the window the "replace" argument names, -1 if none (with @p error set if invalid).
    qsizetype replacedIndex(const QJsonObject &args, QString *error) const
    {
        if (!args.contains(QStringLiteral("replace")))
            return -1;
        return indexOf(args.value(QStringLiteral("replace")).toString(), error);
    }

    /// @brief The first components/values/\<type\>.qml for values of type @p typeName in the
    ///        project, user and compiled-in libraries; a file on disk only if it is trusted.
    ///        An empty URL if there is none (design 0034).
    QUrl findVisualiser(const QString &typeName)
    {
        QString name = typeName;
        name.replace(QStringLiteral("::"), QStringLiteral("_"));
        static const QRegularExpression valid(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
        if (!valid.match(name).hasMatch())
            return { };
        const QString relative = QStringLiteral("/components/values/%1.qml").arg(name);
        const Locations where = locate();
        for (const Library library : { Library::Project, Library::User }) {
            const QString dir = where.directory(library);
            const QString path = dir + relative;
            if (!dir.isEmpty() && QFileInfo::exists(path) && m_guard.isTrusted(path))
                return QUrl::fromLocalFile(path);
        }
        for (const CompiledLibrary &library : compiledLibraries()) {
            if (QFileInfo::exists(library.root + relative))
                return QUrl{ QStringLiteral("qrc") + library.root + relative };
        }
        return { };
    }

    /// @brief Compiles and creates @p source in @p context. @return The root object, or nullptr with @p error set.
    QObject *create(const QmlSource &source, QQmlContext *context, QString *error)
    {
        // A template, or a component it imports, may have changed since it was last loaded.
        clearCache();
        ++m_created;
        QQmlComponent component(engine());
        if (source.text.isNull()) {
            component.loadUrl(source.url);
        } else {
            component.setData(source.text.toUtf8(), source.url);
        }
        if (component.isLoading()) {
            *error = QStringLiteral("The QML loads something asynchronously (a network import?), "
                                    "which is not supported");
            return nullptr;
        }
        QObject *root = component.isReady() ? component.create(context) : nullptr;
        if (!root) {
            const QStringList errors = errorLines(component.errors());
            *error = QStringLiteral("The QML has errors:\n") + errors.join(QLatin1Char('\n'));
            if (const QString hint = objectsHint(errors); !hint.isEmpty())
                *error += u'\n' + hint;
            return nullptr;
        }
        if (!qobject_cast<QQuickWindow *>(root) && !qobject_cast<QQuickItem *>(root)) {
            *error = QStringLiteral("The root object is a %1; it must be a Window or an Item")
                             .arg(QString::fromLatin1(root->metaObject()->className()));
            delete root;
            return nullptr;
        }
        return root;
    }

    /// @brief The window to show for @p root: root itself, or a new window holding the Item.
    static QQuickWindow *windowFor(QObject *root)
    {
        if (auto *window = qobject_cast<QQuickWindow *>(root))
            return window;
        auto *item = qobject_cast<QQuickItem *>(root);
        auto *window = new QQuickWindow;
        item->setParent(window);
        item->setParentItem(window->contentItem());
        const QSize itemSize(qRound(item->width()), qRound(item->height()));
        window->resize(itemSize.width() > 0 && itemSize.height() > 0 ? itemSize : kDefaultSize);
        const QPointer<QQuickItem> guarded(item);
        const auto fit = [window, guarded] {
            if (guarded)
                guarded->setSize(window->size());
        };
        QObject::connect(window, &QWindow::widthChanged, item, fit);
        QObject::connect(window, &QWindow::heightChanged, item, fit);
        fit();
        return window;
    }

    /// @brief Applies the title, size and flags, sets the transient parent, and shows @p w.
    void show(QQuickWindow *w, const QJsonObject &args, const QString &defaultTitle)
    {
        // Shown here, whatever the QML said, so the flags apply from the start.
        w->setVisible(false);
        w->setProperty(kMarker, true);
        if (args.contains(QStringLiteral("title"))) {
            w->setTitle(args.value(QStringLiteral("title")).toString());
        } else if (w->title().isEmpty()) {
            w->setTitle(defaultTitle);
        }
        QSize size = w->size().isEmpty() ? kDefaultSize : w->size();
        if (args.contains(QStringLiteral("width")))
            size.setWidth(qBound(kMinEdge, args.value(QStringLiteral("width")).toInt(), kMaxEdge));
        if (args.contains(QStringLiteral("height"))) {
            size.setHeight(
                    qBound(kMinEdge, args.value(QStringLiteral("height")).toInt(), kMaxEdge));
        }
        w->resize(size);
        // Not taking focus keeps keyboard tests on the application's own windows.
        w->setFlag(Qt::WindowDoesNotAcceptFocus,
                   !args.value(QStringLiteral("acceptFocus")).toBool());
        // With a transient parent the window is not a "primary" window, so it
        // never keeps the application running after its own windows close.
        QWindow *appWindow = applicationWindow();
        w->setTransientParent(appWindow);
        // QML can refuse a close (onClosing: close.accepted = false), and QQuickCloseEvent is
        // private API, so look on the next turn of the event loop whether the window really went.
        connect(w, &QQuickWindow::closing, this, [this, window = QPointer<QQuickWindow>(w)] {
            QTimer::singleShot(0, this, [this, window] {
                if (window && !window->isVisible())
                    forget(window);
            });
        });
        w->show();
        // Some platforms (offscreen, some window managers) activate a new window
        // regardless of the flag; give focus back to the application's window.
        if (!args.value(QStringLiteral("acceptFocus")).toBool() && appWindow
            && QGuiApplication::focusWindow() == w)
            appWindow->requestActivate();
    }

    /// @brief The application's own main or focused window (not one of ours), or nullptr.
    static QWindow *applicationWindow()
    {
        QWindow *focus = QGuiApplication::focusWindow();
        if (focus && focus->property(kMarker).toBool())
            focus = focus->transientParent();
        if (focus)
            return focus;
        const auto windows = QGuiApplication::topLevelWindows();
        for (QWindow *w : windows) {
            if (w->isVisible() && !w->transientParent() && !w->property(kMarker).toBool())
                return w;
        }
        return nullptr;
    }

    /// @brief The reply to ui_open.
    static ToolResult reply(const OpenWindow &w, const QStringList &notes,
                            const QStringList &warnings)
    {
        const QString id = idFor(w.window);
        QString text =
                QStringLiteral("Opened %1 (%2x%3). Close it with ui_close {\"window\": \"%4\"}; "
                               "window_screenshot and object_tree work on it too.")
                        .arg(Gui::describeWindow(w.window))
                        .arg(w.window->width())
                        .arg(w.window->height())
                        .arg(id);
        if (!w.objects.isEmpty())
            text += QStringLiteral("\nObjects: ") + w.objects.join(QStringLiteral("; "));
        for (const QString &note : notes)
            text += u'\n' + note;
        if (!warnings.isEmpty()) {
            text += QStringLiteral("\nWarnings while creating it:\n")
                    + warnings.join(QLatin1Char('\n'));
            if (const QString hint = objectsHint(warnings); !hint.isEmpty())
                text += u'\n' + hint;
        }
        return ToolResult::structured(
                       { { QStringLiteral("window"), id },
                         { QStringLiteral("width"), w.window->width() },
                         { QStringLiteral("height"), w.window->height() },
                         { QStringLiteral("warnings"), QJsonArray::fromStringList(warnings) } })
                .setMessage(text);
    }

    /// @brief Forgets the window @p window (closed by the user) and deletes it later.
    void forget(const QQuickWindow *window)
    {
        for (qsizetype i = 0; i < m_windows.size(); ++i) {
            if (m_windows.at(i).window == window) {
                const OpenWindow closed = m_windows.takeAt(i);
                closed.window->deleteLater();
                if (closed.context)
                    closed.context->deleteLater();
                return;
            }
        }
    }

    /// @brief Destroys @p w's window (and with it the QML objects) and context.
    static void destroy(const OpenWindow &w)
    {
        delete w.window.data();
        delete w.context.data();
    }

    Server *m_server; ///< The server whose event sources the windows see.
    QmlEventBridge *m_bridge; ///< The `sonde` context property (a child).
    QmlTemplateTrust *m_trust; ///< Asks the application's user for trust (a child of the server).
    LibraryGuard m_guard; ///< Checks library files as the engine loads them.
    QQmlEngine *m_engine = nullptr; ///< Engine for the windows (a child), created on first use.
    QList<OpenWindow> m_windows; ///< Open windows, oldest first.
    QTimer m_followTimer; ///< Picks up event sources added later, while windows are open.
    int m_created = 0; ///< Windows created so far, for names.
};

/// @brief Registers ui_open on @p server.
void addOpenTool(Server &server, QmlWindows *windows)
{
    ToolDefinition open;
    open.name = QStringLiteral("ui_open");
    open.title = QStringLiteral("Open a QML window");
    open.description = QStringLiteral(
            "Open a window of your own inside the application, written in QML: give qml, "
            "or the name of a saved template (look in ui_template_list before writing "
            "one). It has an engine of its own: pass the application's objects in "
            "'objects'.");
    open.inputSchema = Schema::object({
            { QStringLiteral("qml"),
              Schema::property(JsonType::String, QStringLiteral("QML document.")) },
            { QStringLiteral("template"),
              Schema::property(JsonType::String, QStringLiteral("A saved template.")) },
            { QStringLiteral("objects"),
              Schema::property(JsonType::Object,
                               QStringLiteral("Application objects to pass in.")) },
            { QStringLiteral("params"),
              Schema::property(JsonType::Object, QStringLiteral("Settings.")) },
            { QStringLiteral("title"),
              Schema::property(JsonType::String, QStringLiteral("Window title.")) },
            { QStringLiteral("width"),
              Schema::property(JsonType::Integer, QStringLiteral("Width.")) },
            { QStringLiteral("height"),
              Schema::property(JsonType::Integer, QStringLiteral("Height.")) },
            { QStringLiteral("replace"),
              Schema::property(JsonType::String,
                               QStringLiteral("Id or title of a window to replace.")) },
            { QStringLiteral("acceptFocus"),
              Schema::property(JsonType::Boolean, QStringLiteral("Let it take keyboard focus.")) },
    });
    server.addAsyncTool(open, [windows](const ToolCall &call) { windows->open(call); });
}

} // namespace

Expected<void> addTemplateLibrary(const QString &name, const QString &resourcePath)
{
    SONDE_CHECK_GUI_THREAD();
    Expected<void> added = registerCompiledLibrary(name, resourcePath);
    if (!added) {
        qCritical(R"(Sonde: addTemplateLibrary("%s", "%s"): %s)", qPrintable(name),
                  qPrintable(resourcePath), qPrintable(added.error().message));
    }
    return added;
}

QmlTemplateTrust *installQmlWindowTools(Server &server)
{
    if (server.hasTool(QStringLiteral("ui_open"))) {
        return server.findChild<QmlTemplateTrust *>(QStringLiteral("sondeTemplateTrust"),
                                                    Qt::FindDirectChildrenOnly);
    }
    // The windows are Qt Quick even in a Qt Widgets application, and input_click
    // {"object": ...}, layout_explain and the like need Quick's item geometry.
    installQuickGuiIntegration();
    auto *windows = new QmlWindows(&server);
    addOpenTool(server, windows);
    installTemplateTools(server, windows->templateEngine());
    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral(
                    "ui_open shows a window you write in QML inside the application, bound to live "
                    "objects. Before writing one, look in ui_template_list: Sonde's own "
                    "instruments "
                    "(strip-chart, timeline, inspector, model-table) chart, trace and tabulate any "
                    "object, and saved templates are in the 'project' (.sonde/qml/) and 'user' "
                    "libraries. A saved template opens only once the user trusts its files; the "
                    "reply "
                    "says what they should run."),
            ToolProfile::Full);

    ToolDefinition close;
    close.name = QStringLiteral("ui_close");
    close.title = QStringLiteral("Close a QML window");
    close.description = QStringLiteral("Close a window opened with ui_open, or all of them.");
    close.inputSchema = Schema::object({
            { QStringLiteral("window"),
              Schema::property(JsonType::String,
                               QStringLiteral("Id or title of a window from ui_open.")) },
            { QStringLiteral("all"),
              Schema::property(JsonType::Boolean, QStringLiteral("Close every such window.")) },
    });
    server.addTool(close, [windows](const QJsonObject &args) { return windows->close(args); });
    return windows->trust();
}

} // namespace Sonde

#include "qmlwindowtools.moc"
