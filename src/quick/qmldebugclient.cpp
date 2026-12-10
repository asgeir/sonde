/// @file qmldebugclient.cpp
/// @brief QmlDebug: an in-process client of the QML engine debug service (design 0022, step 2a).
///
/// Qt's QML debugging runs *services* in the application, which a client
/// talks to through a *connector*. Qt Creator's QML inspector is such a
/// client; this is a smaller one, in the same process. It opens a local
/// socket, asks Qt to connect its debug connector to it
/// (QQmlDebuggingEnabler::connectToLocalDebugger()), and speaks the protocol
/// itself, since Qt's client classes are private:
///
/// - Packets are a little-endian qint32 total size (including itself), then
///   a QDataStream.
/// - The handshake: "QDeclarativeDebugServer" 0, protocol version 1, the
///   services the client wants, its QDataStream version, and true (it reads
///   several messages per packet). The server answers "QDeclarativeDebugClient"
///   0, its version, its services and their versions, and the QDataStream
///   version both sides use from then on.
/// - Then each packet is a service name and its messages (QByteArrays). The
///   engine service's messages are a type ("LIST_ENGINES", ...), a query id,
///   and the arguments; answers are the type with "_R" and the same id.
///
/// The protocol and the engine service's messages were the same in Qt 6.8.0
/// and 6.12.0 (see design 0022).

#include "qmldebugclient_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDataStream>
#include <QtCore/QHash>
#include <QtCore/QLibraryInfo>
#include <QtCore/QPointer>
#include <QtCore/QRandomGenerator>
#include <QtCore/QTimer>
#include <QtCore/QVersionNumber>
#include <QtCore/QtEndian>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>
#include <QtQml/QQmlContext>
#include <QtQml/qqml.h>
#include <QtQml/QQmlDebuggingEnabler>

#include <memory>
#include <optional>
#include <utility>

namespace Sonde::QmlDebug {

namespace {

constexpr int kConnectTimeoutMs = 5000; ///< How long the connector may take to connect.
constexpr int kQueryTimeoutMs = 5000; ///< How long an answer may take.
constexpr qint32 kProtocolVersion = 1; ///< The debug protocol's version.
constexpr qint32 kSignalProperty = 4; ///< The service's property type for signal handlers.

/// @brief The control channel's name, client to server.
QString serverId()
{
    return QStringLiteral("QDeclarativeDebugServer");
}
/// @brief The control channel's name, server to client.
QString clientId()
{
    return QStringLiteral("QDeclarativeDebugClient");
}
/// @brief The engine debug service's name.
QString serviceName()
{
    return QStringLiteral("QmlDebugger");
}

/// @brief Reads one object's own data (no children, no properties).
void readObjectData(QDataStream &ds, ServiceObject *o)
{
    qint32 line = -1;
    qint32 column = -1;
    qint32 id = -1;
    qint32 contextId = -1;
    qint32 parentId = -1;
    ds >> o->url >> line >> column >> o->idString >> o->objectName >> o->typeName >> id >> contextId
            >> parentId;
    o->line = line;
    o->column = column;
    o->debugId = id;
    o->parentId = parentId;
}

/// @brief Reads an object as FETCH_OBJECT_R sends it: its data, its children (only
///        their data: fetches don't recurse) and its properties.
void readObject(QDataStream &ds, ServiceObject *o, QList<ServiceObject> *children)
{
    readObjectData(ds, o);
    qint32 childCount = 0;
    bool recursive = false;
    ds >> childCount >> recursive;
    if (recursive) { // never asked for; its layout would need a recursive reader
        ds.setStatus(QDataStream::ReadCorruptData);
        return;
    }
    for (qint32 i = 0; i < childCount && ds.status() == QDataStream::Ok; ++i) {
        ServiceObject child;
        readObjectData(ds, &child);
        if (children)
            children->append(child);
    }
    qint32 propertyCount = 0;
    ds >> propertyCount;
    for (qint32 i = 0; i < propertyCount && ds.status() == QDataStream::Ok; ++i) {
        qint32 type = 0;
        ServiceProperty p;
        QString binding;
        bool hasNotifySignal = false;
        ds >> type >> p.name >> p.value >> p.typeName >> binding >> hasNotifySignal;
        if (type == kSignalProperty)
            continue; // a signal handler ("onClicked"), not a property
        // Qt 6 doesn't keep a binding's source; any text at all means "bound".
        p.bound = !binding.isEmpty();
        o->properties.append(p);
    }
}

/// @brief Reads a context as LIST_OBJECTS_R sends it, adding every object in it, and in
///        its child contexts, to @p objects.
void readContext(QDataStream &ds, QList<ServiceObject> *objects, int depth = 0)
{
    if (depth > 256) { // a stream that claims to nest this deep is broken
        ds.setStatus(QDataStream::ReadCorruptData);
        return;
    }
    QString name;
    qint32 id = -1;
    qint32 contextCount = 0;
    ds >> name >> id >> contextCount;
    for (qint32 i = 0; i < contextCount && ds.status() == QDataStream::Ok; ++i)
        readContext(ds, objects, depth + 1);
    qint32 objectCount = 0;
    ds >> objectCount;
    for (qint32 i = 0; i < objectCount && ds.status() == QDataStream::Ok; ++i) {
        ServiceObject o;
        readObjectData(ds, &o);
        objects->append(o);
    }
}

/// @brief The QML id of @p object, or an empty string.
QString qmlId(const QObject *object)
{
    const QQmlContext *context = qmlContext(object);
    return context ? context->nameForObject(object) : QString();
}

/// @brief The position of @p object among its parent's children, as the service counts
///        them (it leaves out QQmlContext children), or -1.
int serviceChildIndex(const QObject *object)
{
    const QObject *parent = object->parent();
    if (!parent)
        return -1;
    int index = 0;
    for (const QObject *child : parent->children()) {
        if (child == object)
            return index;
        if (!qobject_cast<const QQmlContext *>(child))
            ++index;
    }
    return -1;
}

/// @brief Whether @p children, as the service listed them, begin as @p object's parent's
///        children do, as serviceChildIndex() counts them, up to and including @p object:
///        the same objectNames in the same order. One name alone could take a sibling for
///        @p object when one before it was added or removed meanwhile (design 0092). Those
///        after it don't move it, and are often new: a Rectangle makes its border's pen the
///        first time something reads it, and Qt adds a child at the end.
bool sameSiblingsBefore(const QObject *object, const QList<ServiceObject> &children)
{
    const QObject *parent = object->parent();
    if (!parent)
        return false;
    qsizetype index = 0;
    for (const QObject *child : parent->children()) {
        if (qobject_cast<const QQmlContext *>(child))
            continue;
        if (index >= children.size() || children.at(index).objectName != child->objectName())
            return false;
        if (child == object)
            return true;
        ++index;
    }
    return false;
}

/// @brief The client: the socket, the handshake, and the queries in flight.
class Client : public QObject
{
public:
    /// @brief What the connection is doing.
    enum class State { Off, Connecting, Ready, Failed };

    /// @brief Called with an answer's stream (after its type and id), or nullptr on failure.
    using Reply = std::function<void(QDataStream *answer, const QString &error)>;

    Client() = default;
    Q_DISABLE_COPY_MOVE(Client)
    ~Client() override = default;

    /// @brief See QmlDebug::start().
    void start()
    {
        if (m_started)
            return;
        m_started = true;
        const QByteArray setting = qgetenv("SONDE_QML_DEBUG").trimmed().toLower();
        if (setting == "0" || setting == "off" || setting == "false" || setting == "no") {
            m_status = QStringLiteral("off: SONDE_QML_DEBUG is %1")
                               .arg(QString::fromLocal8Bit(setting));
            return;
        }
#if QT_CONFIG(qml_debug)
        if (!QCoreApplication::instance()) {
            fail(QStringLiteral("QML debugging wasn't started: installQuickIntegration() was "
                                "called before the application object existed"));
            return;
        }
        for (const QString &arg : QCoreApplication::arguments()) {
            if (arg.startsWith(QLatin1String("-qmljsdebugger"))) {
                fail(QStringLiteral(
                        "off: the application was started with -qmljsdebugger (Qt Creator's QML "
                        "debugger), which takes the only QML debug connector a process can have"));
                return;
            }
        }
        m_server.setSocketOptions(QLocalServer::UserAccessOption);
        const QString name = QStringLiteral("sonde-qmldebug-%1-%2")
                                     .arg(QCoreApplication::applicationPid())
                                     .arg(QRandomGenerator::global()->generate(), 0, 16);
        if (!m_server.listen(name)) {
            fail(QStringLiteral("couldn't open a local socket for the QML debug connector: %1")
                         .arg(m_server.errorString()));
            return;
        }
        connect(&m_server, &QLocalServer::newConnection, this, &Client::accept);
        QQmlDebuggingEnabler::enableDebugging(false); // without Qt's warning
        QQmlDebuggingEnabler::setServices({ serviceName() });
        if (!QQmlDebuggingEnabler::connectToLocalDebugger(m_server.fullServerName())) {
            m_server.close();
            fail(QStringLiteral("Qt didn't start the QML debug connector (is another one "
                                "running?)"));
            return;
        }
        m_state = State::Connecting;
        m_status = QStringLiteral("connecting to the QML engine debug service");
        QTimer::singleShot(kConnectTimeoutMs, this, [this] {
            if (m_state == State::Connecting) {
                fail(QStringLiteral(
                             "the QML debug connector didn't connect within %1 ms; are Qt's "
                             "qmldbg_server, qmldbg_local and qmldbg_debugger plugins deployed?")
                             .arg(kConnectTimeoutMs));
            }
        });
#else
        m_status = QStringLiteral("unavailable: this Qt was built without QML debugging");
#endif
    }

    /// @brief See QmlDebug::isAvailable().
    bool isAvailable() const { return m_state == State::Ready; }
    /// @brief See QmlDebug::status().
    QString status() const
    {
        return m_state == State::Ready ? QStringLiteral("available") : m_status;
    }

    /// @brief Sends @p type with query id and @p arguments to the service; @p reply gets the answer.
    void query(const QByteArray &type, const std::function<void(QDataStream &)> &arguments,
               QObject *context, Reply reply)
    {
        if (m_state == State::Connecting) {
            // Still shaking hands (just after startup): ask once it is done, or fails.
            m_waiting.append([this, type, arguments, guard = QPointer<QObject>(context),
                              reply = std::move(reply)] {
                if (guard)
                    query(type, arguments, guard, reply);
            });
            return;
        }
        if (m_state != State::Ready) {
            reply(nullptr, status());
            return;
        }
        const qint32 id = m_nextQueryId++;
        QByteArray message;
        {
            QDataStream ds(&message, QIODevice::WriteOnly);
            ds.setVersion(m_version);
            ds << type << id;
            if (arguments)
                arguments(ds);
        }
        QByteArray packet;
        {
            QDataStream ds(&packet, QIODevice::WriteOnly);
            ds.setVersion(m_version);
            ds << serviceName() << message;
        }
        m_pending.insert(id, { QPointer<QObject>(context), std::move(reply) });
        send(packet);
        QTimer::singleShot(kQueryTimeoutMs, this, [this, id] {
            if (const auto pending = takePending(id); pending && pending->context) {
                pending->reply(nullptr,
                               QStringLiteral("the QML engine debug service didn't answer "
                                              "within %1 ms")
                                       .arg(kQueryTimeoutMs));
            }
        });
    }

private:
    /// @brief A query waiting for its answer.
    struct Pending
    {
        QPointer<QObject> context; ///< The answer is dropped if this is gone.
        Reply reply; ///< Gets the answer.
    };

    /// @brief Removes and returns query @p id, if it is still waiting.
    std::optional<Pending> takePending(qint32 id)
    {
        const auto it = m_pending.find(id);
        if (it == m_pending.end())
            return std::nullopt;
        Pending p = std::move(it.value());
        m_pending.erase(it);
        return p;
    }

    /// @brief Stops for good, with @p why as the status; fails every query in flight.
    void fail(const QString &why)
    {
        m_state = State::Failed;
        m_status = why;
        const auto pending = std::exchange(m_pending, { });
        for (const Pending &p : pending) {
            if (p.context)
                p.reply(nullptr, why);
        }
        sendWaiting(); // they fail now, with the status
    }

    /// @brief Sends (or fails) the queries made while connecting.
    void sendWaiting()
    {
        const auto waiting = std::exchange(m_waiting, { });
        for (const auto &ask : waiting)
            ask();
    }

    /// @brief The debug connector connected: say hello.
    void accept()
    {
        QLocalSocket *socket = m_server.nextPendingConnection();
        if (!socket || m_socket) {
            delete socket;
            return;
        }
        m_socket = socket;
        m_server.close(); // one connection: the connector's
        connect(m_socket, &QLocalSocket::readyRead, this, &Client::readPackets);
        connect(m_socket, &QLocalSocket::disconnected, this,
                [this] { fail(QStringLiteral("the QML debug connection closed")); });
        QByteArray hello;
        {
            // Before the handshake, both sides use Qt 4.7's QDataStream format.
            QDataStream ds(&hello, QIODevice::WriteOnly);
            ds.setVersion(QDataStream::Qt_4_7);
            ds << serverId() << static_cast<qint32>(0) << kProtocolVersion
               << QStringList{ serviceName() }
               << static_cast<qint32>(QDataStream::Qt_DefaultCompiledVersion) << true;
        }
        send(hello);
    }

    /// @brief Sends one packet: its size, then @p data.
    void send(const QByteArray &data)
    {
        if (!m_socket)
            return;
        const auto size = qToLittleEndian(static_cast<qint32>(data.size() + 4));
        m_socket->write(
                reinterpret_cast<const char *>(&size),
                sizeof(size)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes of an integer
        m_socket->write(data);
    }

    /// @brief Takes every whole packet off the socket.
    void readPackets()
    {
        m_buffer += m_socket->readAll();
        while (m_buffer.size() >= 4) {
            const auto size = qFromLittleEndian<qint32>(m_buffer.constData());
            if (size < 4) {
                m_socket->abort();
                fail(QStringLiteral("the QML debug connection sent a broken packet"));
                return;
            }
            if (m_buffer.size() < size)
                return;
            const QByteArray packet = m_buffer.mid(4, size - 4);
            m_buffer.remove(0, size);
            handlePacket(packet);
            if (m_state == State::Failed)
                return;
        }
    }

    /// @brief One packet: the handshake's answer, or the service's messages.
    void handlePacket(const QByteArray &packet)
    {
        QDataStream ds(packet);
        ds.setVersion(m_version);
        QString name;
        ds >> name;
        if (name == clientId()) {
            qint32 op = -1;
            qint32 version = 0;
            QStringList services;
            QList<float> serviceVersions;
            ds >> op >> version >> services >> serviceVersions;
            if (op != 0)
                return; // service announcements: everything is registered before the handshake
            if (!ds.atEnd()) {
                qint32 streamVersion = 0;
                ds >> streamVersion;
                m_version = static_cast<QDataStream::Version>(streamVersion);
            }
            if (ds.status() != QDataStream::Ok || version < kProtocolVersion) {
                fail(QStringLiteral("the QML debug handshake failed"));
            } else if (!services.contains(serviceName())) {
                fail(QStringLiteral("the QML engine debug service isn't available; is Qt's "
                                    "qmldbg_debugger plugin deployed?"));
            } else {
                m_state = State::Ready;
                sendWaiting();
            }
            return;
        }
        if (name != serviceName())
            return;
        while (!ds.atEnd() && ds.status() == QDataStream::Ok) {
            QByteArray message;
            ds >> message;
            handleMessage(message);
        }
    }

    /// @brief One message of the engine service: an answer to a query.
    void handleMessage(const QByteArray &message)
    {
        QDataStream ds(message);
        ds.setVersion(m_version);
        QByteArray type;
        qint32 id = -1;
        ds >> type >> id;
        const auto pending = takePending(id);
        if (pending && pending->context)
            pending->reply(&ds, { });
    }

    QLocalServer m_server; ///< Where the debug connector connects.
    QPointer<QLocalSocket> m_socket; ///< The connection, once there is one.
    QByteArray m_buffer; ///< Bytes of a packet still arriving.
    QDataStream::Version m_version =
            QDataStream::Qt_DefaultCompiledVersion; ///< Agreed in the handshake.
    QHash<qint32, Pending> m_pending; ///< Queries waiting for answers, by id.
    QList<std::function<void()>> m_waiting; ///< Queries made while connecting.
    qint32 m_nextQueryId = 1; ///< Id of the next query.
    State m_state = State::Off; ///< What the connection is doing.
    QString m_status = QStringLiteral(
            "off: installQuickIntegration() turns it on"); ///< Why it isn't available.
    bool m_started = false; ///< Whether start() ran.
};

/// @brief The process-wide client, created on first use. Main thread only.
Client &client()
{
    static auto *c =
            new Client; // NOLINT(cppcoreguidelines-owning-memory): lives as long as the process
    return *c;
}

/// @brief Debug ids already found, by object: they stay the same while the object lives.
QHash<QObject *, std::pair<QPointer<QObject>, int>> &knownIds()
{
    static QHash<QObject *, std::pair<QPointer<QObject>, int>> ids;
    return ids;
}

/// @brief Whether @p object is the root of a component instance: those are the objects
///        the service lists (LIST_OBJECTS), each the context object of its own context.
bool isComponentRoot(const QObject *object)
{
    const QQmlContext *context = qmlContext(object);
    return context && context->contextObject() == object;
}

/// @brief Whether the simple property values the service sent for @p entry are @p object's.
///
/// Tells apart component instances that look the same by name, id and file
/// (delegates). Only values the service sent as they are count: it sends an
/// object property as the object's name, for example.
bool sameValues(const ServiceObject &entry, const QObject *object)
{
    int compared = 0;
    for (const ServiceProperty &p : entry.properties) {
        const int type = p.value.metaType().id();
        if (type != QMetaType::Bool && type != QMetaType::Int && type != QMetaType::Double
            && type != QMetaType::QString) {
            continue;
        }
        const QVariant local = object->property(p.name.toLatin1().constData());
        if (local.metaType() != p.value.metaType())
            continue;
        if (local != p.value)
            return false;
        ++compared;
    }
    return compared > 0;
}

/// @brief Finds an object's debug id, then fetches it with its properties.
///
/// The service lists only the roots of component instances, with their
/// objectName, QML id and file. So the lookup finds the nearest ancestor that
/// is such a root and that the listing names unambiguously (comparing property
/// values when instances look the same), then walks down from it, one level
/// at a time, by position among each object's children (the service counts
/// them as QObject::children() without QQmlContext objects). Fetches never
/// recurse: a recursive fetch makes the service create deferred objects.
class Lookup : public std::enable_shared_from_this<Lookup>
{
public:
    /// @brief Called with a fetched object and its children's own data.
    using Fetched = std::function<void(const ServiceObject &, const QList<ServiceObject> &)>;

    /// @brief Looks up @p object for @p done, unless @p context goes away first.
    Lookup(QObject *object, QObject *context, FetchCallback done)
        : m_context(context), m_done(std::move(done))
    {
        for (QObject *o = object; o; o = o->parent())
            m_chain << QPointer<QObject>(o);
    }

    /// @brief Starts with the cached id, if there is one, else with the engines.
    void start()
    {
        QObject *target = m_chain.constFirst().data();
        if (const auto known = knownIds().constFind(target);
            known != knownIds().cend() && known->first == target) {
            fetchTarget(known->second);
            return;
        }
        const auto self = shared_from_this();
        client().query(QByteArrayLiteral("LIST_ENGINES"), nullptr, m_context,
                       [self](QDataStream *answer, const QString &error) {
                           self->enginesListed(answer, error);
                       });
    }

private:
    /// @brief LIST_ENGINES answered: list each engine's objects.
    void enginesListed(QDataStream *answer, const QString &error)
    {
        if (!answer) {
            fail(error);
            return;
        }
        qint32 count = 0;
        *answer >> count;
        QList<int> engines;
        for (qint32 i = 0; i < count && answer->status() == QDataStream::Ok; ++i) {
            QString name;
            qint32 id = -1;
            *answer >> name >> id;
            engines << id;
        }
        if (engines.isEmpty()) {
            fail(QStringLiteral("the QML engine debug service knows no QML engine; it only "
                                "learns of engines created after Sonde's Quick integration "
                                "was installed"));
            return;
        }
        listObjects(engines);
    }

    /// @brief Gathers the component roots of @p engines, one engine at a time.
    void listObjects(QList<int> engines)
    {
        if (engines.isEmpty()) {
            pickRoot(0);
            return;
        }
        const int engine = engines.takeFirst();
        const auto self = shared_from_this();
        client().query(
                QByteArrayLiteral("LIST_OBJECTS"),
                [engine](QDataStream &ds) { ds << static_cast<qint32>(engine); }, m_context,
                [self, engines](QDataStream *answer, const QString &error) {
                    self->objectsListed(answer, error, engines);
                });
    }

    /// @brief LIST_OBJECTS answered for one engine: keep its roots, then the next engine.
    void objectsListed(QDataStream *answer, const QString &error, const QList<int> &engines)
    {
        if (!answer) {
            fail(error);
            return;
        }
        if (!answer->atEnd())
            readContext(*answer, &m_listed);
        if (answer->status() != QDataStream::Ok) {
            fail(QStringLiteral("the QML engine debug service's object list couldn't be read"));
            return;
        }
        listObjects(engines);
    }

    /// @brief The listed roots that could be @p object, by objectName, QML id and file.
    QList<ServiceObject> listedAs(const QObject *object) const
    {
        const QQmlContext *context = qmlContext(object);
        const QUrl url = context ? context->baseUrl() : QUrl();
        QList<ServiceObject> found;
        for (const ServiceObject &o : m_listed) {
            if (o.objectName == object->objectName() && o.idString == qmlId(object)
                && (o.url == url || url.isEmpty() || o.url.isEmpty())) {
                found << o;
            }
        }
        return found;
    }

    /// @brief Looks for the nearest component root, from chain index @p from up.
    void pickRoot(int from)
    {
        for (int k = from; k < m_chain.size(); ++k) {
            const QObject *ancestor = m_chain.at(k).data();
            if (!ancestor) {
                fail(QStringLiteral("the object was destroyed"));
                return;
            }
            if (!isComponentRoot(ancestor))
                continue;
            const QList<ServiceObject> candidates = listedAs(ancestor);
            if (candidates.size() == 1) {
                walk(candidates.constFirst().debugId, k);
                return;
            }
            if (candidates.size() > 1) {
                compareValues(candidates, k, 0, -1);
                return;
            }
        }
        QString why = QStringLiteral(
                "the QML engine debug service doesn't list the component this object belongs "
                "to, or lists several it can't tell apart. It lists components created in "
                "engines created after Sonde's Quick integration was installed");
        if (QLibraryInfo::version() < QVersionNumber(6, 12)) {
            // "QtQml: Collect objects from all contexts for debugger" (Qt 6.12).
            why += QStringLiteral(", and before Qt 6.12 only those created in an engine's root "
                                  "context: not, for example, the delegates of views and "
                                  "Repeaters (this is Qt %1)")
                           .arg(QLibraryInfo::version().toString());
        }
        fail(why);
    }

    /// @brief Fetches candidate @p index of @p candidates for chain index @p k, and keeps
    ///        the one whose values match (@p match); the next root up if none or several do.
    void compareValues(const QList<ServiceObject> &candidates, int k, int index, int match)
    {
        if (index == candidates.size()) {
            if (match >= 0) {
                walk(match, k);
            } else {
                pickRoot(k + 1); // none matched: try the next root up
            }
            return;
        }
        const auto self = shared_from_this();
        const int id = candidates.at(index).debugId;
        fetch(id, true,
              [self, candidates, k, index, match, id](const ServiceObject &o,
                                                      const QList<ServiceObject> &) {
                  const QObject *ancestor = self->m_chain.at(k).data();
                  if (!ancestor) {
                      self->fail(QStringLiteral("the object was destroyed"));
                      return;
                  }
                  if (!sameValues(o, ancestor)) {
                      self->compareValues(candidates, k, index + 1, match);
                  } else if (match >= 0) {
                      self->pickRoot(k + 1); // two matched: try the next root up
                  } else {
                      self->compareValues(candidates, k, index + 1, id);
                  }
              });
    }

    /// @brief Walks down from @p id, which is chain index @p level, to the target.
    void walk(int id, int level)
    {
        if (level == 0) {
            fetchTarget(id);
            return;
        }
        const QObject *child = m_chain.at(level - 1).data();
        if (!child) {
            fail(QStringLiteral("the object was destroyed"));
            return;
        }
        const int index = serviceChildIndex(child);
        const auto self = shared_from_this();
        fetch(id, false,
              [self, level, index](const ServiceObject &, const QList<ServiceObject> &children) {
                  self->walked(level, index, children);
              });
    }

    /// @brief One level down: the child at @p index of @p children is chain index @p level - 1.
    void walked(int level, int index, const QList<ServiceObject> &children)
    {
        const QObject *expected = m_chain.at(level - 1).data();
        if (!expected || index < 0 || !sameSiblingsBefore(expected, children)) {
            fail(QStringLiteral("the object tree changed while the QML engine debug service "
                                "was asked; try again"));
            return;
        }
        walk(children.at(index).debugId, level - 1);
    }

    /// @brief Fetches the target, @p id, with its properties, and answers.
    void fetchTarget(int id)
    {
        const auto self = shared_from_this();
        fetch(id, true, [self, id](const ServiceObject &o, const QList<ServiceObject> &) {
            self->targetFetched(id, o);
        });
    }

    /// @brief The target, @p id, came back as @p o: check it, remember its id, answer.
    void targetFetched(int id, const ServiceObject &o)
    {
        QObject *target = m_chain.constFirst().data();
        if (!target) {
            fail(QStringLiteral("the object was destroyed"));
            return;
        }
        if (o.objectName != target->objectName()) {
            knownIds().remove(target);
            fail(QStringLiteral("the object changed while the QML engine debug service was "
                                "asked; try again"));
            return;
        }
        if (knownIds().size() > 1024)
            knownIds().removeIf([](const auto &entry) { return !entry.value().first; });
        knownIds().insert(target, { QPointer<QObject>(target), id });
        m_done(&o, { });
    }

    /// @brief Fetches object @p id (with its properties if @p properties) and its children's
    ///        own data, then calls @p then. One fetch at a time: the lookup is a sequence.
    void fetch(int id, bool properties, Fetched then)
    {
        m_fetched = std::move(then);
        const auto self = shared_from_this();
        client().query(
                QByteArrayLiteral("FETCH_OBJECT"),
                [id, properties](QDataStream &ds) {
                    ds << static_cast<qint32>(id) << false << properties; // never recursive
                },
                m_context,
                [self, id](QDataStream *answer, const QString &error) {
                    if (!answer) {
                        self->fail(error);
                        return;
                    }
                    ServiceObject o;
                    QList<ServiceObject> children;
                    if (!answer->atEnd())
                        readObject(*answer, &o, &children);
                    if (answer->status() != QDataStream::Ok || o.debugId != id) {
                        self->fail(QStringLiteral("the QML engine debug service's answer "
                                                  "couldn't be read, or the object is gone"));
                        return;
                    }
                    const Fetched next = std::exchange(self->m_fetched, { });
                    next(o, children);
                });
    }

    /// @brief Answers with @p why.
    void fail(const QString &why) { m_done(nullptr, why); }

    QPointer<QObject> m_context; ///< The answer is dropped if this is gone.
    FetchCallback m_done; ///< Gets the answer.
    QList<QPointer<QObject>> m_chain; ///< The target, then its parents up to the top.
    QList<ServiceObject> m_listed; ///< The component roots the service listed.
    Fetched m_fetched; ///< What the fetch in flight continues with.
};

} // namespace

void start()
{
    client().start();
}

bool isAvailable()
{
    return client().isAvailable();
}

QString status()
{
    return client().status();
}

void fetchProperties(QObject *object, QObject *context, const FetchCallback &done)
{
    std::make_shared<Lookup>(object, context, done)->start();
}

} // namespace Sonde::QmlDebug
