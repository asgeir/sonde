// The plain server's client: a Qt application with Sonde, as usual. It sends the server
// commands at a steady rate, and marks each when it sends it and when the server's update
// for it comes back (design 0068), so `sonde marks` can time each leg of the round trip.

#include <sonde/introspectiontools.h>
#include <sonde/marks.h>
#include <sonde/server.h>

#include <QtCore/QCommandLineParser>
#include <QtCore/QCoreApplication>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpSocket>

#include <cstdio>

/// @brief Sends "set speed N cN" lines, and counts the updates that come back.
class CommandClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int sent READ sent NOTIFY changed)
    Q_PROPERTY(int updates READ updates NOTIFY changed)
    Q_PROPERTY(int ratePerSecond READ ratePerSecond WRITE setRatePerSecond NOTIFY changed)
    Q_PROPERTY(bool connected READ isConnected NOTIFY changed)

public:
    /// @brief Connects to the server on @p port and sends @p rate commands a second, @p count in all (0: no end).
    CommandClient(quint16 port, int rate, int count, QObject *parent = nullptr)
        : QObject(parent), m_count(count)
    {
        setObjectName(QStringLiteral("commands"));
        connect(&m_socket, &QTcpSocket::connected, this, &CommandClient::changed);
        connect(&m_socket, &QTcpSocket::readyRead, this, &CommandClient::readUpdates);
        connect(&m_timer, &QTimer::timeout, this, &CommandClient::sendOne);
        m_timer.setTimerType(Qt::PreciseTimer);
        setRatePerSecond(rate);
        m_socket.connectToHost(QStringLiteral("127.0.0.1"), port);
    }

    /// @brief Commands sent.
    int sent() const { return m_sent; }
    /// @brief Updates received.
    int updates() const { return m_updates; }
    /// @brief Commands sent a second.
    int ratePerSecond() const { return m_rate; }
    /// @brief Whether the client is connected to the server.
    bool isConnected() const { return m_socket.state() == QAbstractSocket::ConnectedState; }

    /// @brief Sends @p rate commands a second; 0 stops sending.
    void setRatePerSecond(int rate)
    {
        m_rate = qBound(0, rate, 10000);
        if (m_rate == 0) {
            m_timer.stop();
        } else {
            m_timer.start(1000 / m_rate);
        }
        emit changed();
    }

signals:
    /// @brief Emitted when a count, the rate or the connection changes.
    void changed();

private:
    /// @brief Sends one command, marking client.send with its id.
    void sendOne()
    {
        if (!isConnected())
            return;
        if (m_count > 0 && m_sent >= m_count) {
            m_timer.stop();
            return;
        }
        ++m_sent;
        const QByteArray id = "c" + QByteArray::number(m_sent);
        Sonde::mark("client.send",
                    std::string_view(id.constData(), static_cast<std::size_t>(id.size())));
        m_socket.write("set speed " + QByteArray::number(m_sent) + ' ' + id + '\n');
        emit changed();
    }

    /// @brief Reads the server's updates, marking client.update with each id.
    void readUpdates()
    {
        while (m_socket.canReadLine()) {
            const QList<QByteArray> words = m_socket.readLine().trimmed().split(' ');
            if (words.size() != 4 || words.at(0) != "update")
                continue;
            const QByteArray &id = words.at(3);
            Sonde::mark("client.update",
                        std::string_view(id.constData(), static_cast<std::size_t>(id.size())));
            ++m_updates;
        }
        emit changed();
    }

    QTcpSocket m_socket; ///< The connection to the server.
    QTimer m_timer; ///< Sends each command.
    int m_rate = 0; ///< Commands a second.
    int m_count = 0; ///< Commands to send in all; 0: no end.
    int m_sent = 0; ///< Commands sent.
    int m_updates = 0; ///< Updates received.
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("plain-client"));
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({ QStringLiteral("port"), QStringLiteral("The server's port."),
                       QStringLiteral("PORT") });
    parser.addOption({ QStringLiteral("rate"), QStringLiteral("Commands a second (default 100)."),
                       QStringLiteral("N"), QStringLiteral("100") });
    parser.addOption({ QStringLiteral("count"),
                       QStringLiteral("Commands in all; 0 for no end (default)."),
                       QStringLiteral("N"), QStringLiteral("0") });
    parser.process(app);
    const auto port = static_cast<quint16>(parser.value(QStringLiteral("port")).toUInt());
    if (port == 0) {
        static_cast<void>(std::fputs("give the server's port: --port PORT\n", stderr));
        return 2;
    }

    Sonde::Server server;
    server.setServerInfo(QStringLiteral("plain-client"), QStringLiteral("1.0"));
    Sonde::installIntrospectionTools(server);
    server.listenFromEnvironment();

    const CommandClient client(port, parser.value(QStringLiteral("rate")).toInt(),
                               parser.value(QStringLiteral("count")).toInt(), &app);
    return QCoreApplication::exec();
}

#include "client.moc"
