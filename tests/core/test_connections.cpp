// What an object's signals are connected to, read from Qt's connection lists (design 0125).

#include "connections_p.h"
#include "objectnames_p.h"
#include "signalcapture_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaMethod>
#include <QtCore/QObject>
#include <QtCore/QThread>

#include <atomic>

#include <gtest/gtest.h>

using Sonde::Detail::ConnectionFacts;
using Sonde::Detail::connectionsOf;

namespace {

/// @brief objectNameChanged()'s index, as Qt's lists number it.
int nameChanged()
{
    return Sonde::SlotRecording::signalIndexOf(
            QMetaMethod::fromSignal(&QObject::objectNameChanged));
}

/// @brief The connections of objectNameChanged() of @p sender.
QList<ConnectionFacts> nameChangedOf(const QObject *sender)
{
    return connectionsOf(sender, { nameChanged() }).value(0);
}

/// @brief A free function, for its name.
void sondeTestNameChanged(const QString & /*name*/) { }

} // namespace

TEST(Connections, TheCheckReadsItsOwnConnectionsBack)
{
    EXPECT_EQ(Sonde::Detail::connectionsProblem(), QString());
}

TEST(Connections, ASignalWithNoConnectionsHasNone)
{
    const QObject sender;
    EXPECT_TRUE(nameChangedOf(&sender).isEmpty());
    const QObject other;
    QObject::connect(&other, &QObject::destroyed, &sender, &QObject::deleteLater);
    EXPECT_TRUE(nameChangedOf(&other).isEmpty()); // another signal's connection isn't counted
}

TEST(Connections, AMethodsConnectionGivesItsMethodAndType)
{
    const QObject sender;
    const QObject receiver;
    QObject::connect(&sender, SIGNAL(objectNameChanged(QString)), &receiver, SLOT(deleteLater()),
                     Qt::QueuedConnection);
    const QList<ConnectionFacts> facts = nameChangedOf(&sender);
    ASSERT_EQ(facts.size(), 1);
    EXPECT_EQ(facts.at(0).receiver, &receiver);
    EXPECT_TRUE(facts.at(0).sameThread);
    EXPECT_EQ(facts.at(0).type, Qt::QueuedConnection);
    EXPECT_FALSE(facts.at(0).isSlotObject);
    EXPECT_EQ(facts.at(0).method, QObject::staticMetaObject.indexOfSlot("deleteLater()"));
    EXPECT_FALSE(facts.at(0).sondes);
}

TEST(Connections, ConnectionsAreInTheOrderQtCallsThem)
{
    const QObject sender;
    const QObject first;
    const QObject second;
    QObject::connect(&sender, &QObject::objectNameChanged, &first, &sondeTestNameChanged);
    QObject::connect(&sender, &QObject::objectNameChanged, &second, &QObject::deleteLater);
    const QList<ConnectionFacts> facts = nameChangedOf(&sender);
    ASSERT_EQ(facts.size(), 2);
    EXPECT_EQ(facts.at(0).receiver, &first);
    EXPECT_EQ(facts.at(1).receiver, &second);
}

TEST(Connections, ALambdasConnectionIsNamedByWhereItIs)
{
    const QObject sender;
    const QObject receiver;
    QObject::connect(&sender, &QObject::objectNameChanged, &receiver, [](const QString &) { });
    const QList<ConnectionFacts> facts = nameChangedOf(&sender);
    ASSERT_EQ(facts.size(), 1);
    EXPECT_TRUE(facts.at(0).isSlotObject);
    EXPECT_EQ(facts.at(0).type, Qt::AutoConnection);
    // Named where the binary has symbols, as traces name it; else a module and an offset.
    if (facts.at(0).function.isString()) {
        EXPECT_TRUE(facts.at(0).function.toString().contains(
                QLatin1String("ALambdasConnectionIsNamedByWhereItIs")))
                << facts.at(0).function.toString().toStdString();
    } else {
        EXPECT_TRUE(facts.at(0).function.isObject());
    }
}

TEST(Connections, AMemberFunctionPointersConnectionNamesTheMember)
{
    const QObject sender;
    const QObject receiver;
    QObject::connect(&sender, &QObject::objectNameChanged, &receiver, &QObject::deleteLater);
    const QList<ConnectionFacts> facts = nameChangedOf(&sender);
    ASSERT_EQ(facts.size(), 1);
    EXPECT_TRUE(facts.at(0).isSlotObject);
    // Named where the binary has symbols (macOS); on Linux, where the slot object's function
    // isn't exported, a module and an offset, as traces name it.
    if (facts.at(0).function.isString()) {
        EXPECT_TRUE(facts.at(0).function.toString().contains(QLatin1String("QObject")))
                << facts.at(0).function.toString().toStdString();
    } else {
        EXPECT_TRUE(facts.at(0).function.toObject().contains(QStringLiteral("module")))
                << QJsonDocument(facts.at(0).function.toObject()).toJson().toStdString();
    }
}

TEST(Connections, ADisconnectedConnectionIsGone)
{
    const QObject sender;
    const QObject receiver;
    const QMetaObject::Connection c = QObject::connect(&sender, &QObject::objectNameChanged,
                                                       &receiver, &QObject::deleteLater);
    QObject::connect(&sender, &QObject::objectNameChanged, &receiver, &sondeTestNameChanged);
    QObject::disconnect(c);
    const QList<ConnectionFacts> facts = nameChangedOf(&sender);
    ASSERT_EQ(facts.size(), 1);
    EXPECT_EQ(facts.at(0).receiver, &receiver);
}

TEST(Connections, AReceiverOfAnotherThreadIsOnlyItsAddress)
{
    const QObject sender;
    QThread thread;
    thread.start();
    auto *receiver = new QObject;
    receiver->moveToThread(&thread);
    QObject::connect(&sender, &QObject::objectNameChanged, receiver, &sondeTestNameChanged,
                     Qt::QueuedConnection);
    const QList<ConnectionFacts> facts = nameChangedOf(&sender);
    QObject::connect(&thread, &QThread::finished, receiver, &QObject::deleteLater);
    thread.quit();
    thread.wait();
    ASSERT_EQ(facts.size(), 1);
    EXPECT_EQ(facts.at(0).receiver, receiver);
    EXPECT_FALSE(facts.at(0).sameThread);
    // Nothing else is read: the connection may go at any moment, and its slot object with it.
    EXPECT_FALSE(facts.at(0).isSlotObject);
    EXPECT_EQ(facts.at(0).type, 0);
    EXPECT_TRUE(facts.at(0).function.isUndefined() || facts.at(0).function.isNull());
}

TEST(Connections, ListingWhileAnotherThreadConnectsDisconnectsAndDestroysIsSafe)
{
    // Run under ThreadSanitizer in CI: the walk races with nothing Qt doesn't.
    QObject sender;
    QThread thread;
    thread.start();
    QObject context;
    context.moveToThread(&thread);
    std::atomic<bool> stop{ false };
    std::atomic<int> rounds{ 0 };
    QMetaObject::invokeMethod(&context, [&sender, &stop, &rounds] {
        while (!stop.load()) {
            const auto *receiver = new QObject;
            const QMetaObject::Connection c =
                    QObject::connect(&sender, &QObject::objectNameChanged, receiver,
                                     &sondeTestNameChanged, Qt::DirectConnection);
            QObject::connect(
                    &sender, &QObject::objectNameChanged, receiver, [](const QString &) { },
                    Qt::QueuedConnection);
            if (rounds.load() % 2 == 0)
                QObject::disconnect(c);
            delete receiver; // its other connection goes with it
            rounds.fetch_add(1);
        }
    });
    const QObject mine;
    QObject::connect(&sender, &QObject::objectNameChanged, &mine, &QObject::deleteLater);
    int listed = 0;
    while (rounds.load() < 2000 || listed < 2000) {
        const QList<ConnectionFacts> facts = nameChangedOf(&sender);
        ASSERT_FALSE(facts.isEmpty());
        int ours = 0;
        for (const ConnectionFacts &fact : facts) {
            if (fact.sameThread) {
                ++ours;
                EXPECT_EQ(fact.receiver, &mine);
            }
        }
        EXPECT_EQ(ours, 1);
        ++listed;
    }
    stop.store(true);
    thread.quit();
    thread.wait();
}

TEST(Connections, ANameCopysConnectionsAreSondesOwnByTheirReceiver)
{
    // The 1.19.0 review: told apart by their receiver, not by their function's name, which
    // a build without symbols can't give.
    QThread thread;
    thread.start();
    auto *object = new QObject;
    object->moveToThread(&thread);
    Sonde::Detail::ObjectNames::get().watch(object);
    QList<ConnectionFacts> facts;
    QMetaObject::invokeMethod(
            object, [&facts, object] { facts = nameChangedOf(object); },
            Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(object, &QObject::deleteLater);
    thread.quit();
    thread.wait();
    ASSERT_FALSE(facts.isEmpty());
    for (const ConnectionFacts &fact : std::as_const(facts)) {
        EXPECT_TRUE(Sonde::SlotRecording::isOwnReceiver(fact.receiver));
        EXPECT_TRUE(fact.sondes);
    }
}

TEST(Connections, AReadOnAThreadThatHasEndedSaysSoAtOnce)
{
    // With no limit, as a limit of 0 means: the answer mustn't wait for a thread that can't
    // run the read (the 1.19.0 review).
    QThread thread;
    thread.start();
    auto *object = new QObject;
    object->moveToThread(&thread);
    thread.quit();
    thread.wait();
    QObject context;
    Sonde::Detail::ConnectionRequest request;
    request.sender = object;
    request.signalIndexes = { nameChanged() };
    request.thread = &thread;
    bool answered = false;
    QString why;
    Sonde::Detail::readConnections(
            { request }, &context, std::chrono::milliseconds::zero(),
            [&answered, &why](const QList<Sonde::Detail::ConnectionAnswer> &answers) {
                answered = true;
                why = answers.value(0).why;
            });
    const QDeadlineTimer deadline(5000);
    while (!answered && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    delete object;
    EXPECT_TRUE(answered);
    EXPECT_EQ(why, QStringLiteral("its thread has ended"));
}
