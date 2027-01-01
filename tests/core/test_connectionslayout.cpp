// Sonde's copy of QtCore's connection lists (design 0125) has Qt's layout. Built only where
// Qt's private headers are installed (Qt6::CorePrivate); CI builds it.

#include "connections_p.h"
#include "eventfilters_p.h"

#include <QtCore/private/qmetaobject_p.h>
#include <QtCore/private/qobject_p_p.h>

#include <cstddef>
#include <cstring>

#include <gtest/gtest.h>

using Sonde::Detail::ConnectionDataLayout;
using Sonde::Detail::ConnectionLayout;
using Sonde::Detail::ConnectionListLayout;
using Sonde::Detail::ConnectionTail;
using Sonde::Detail::SignalVectorLayout;

static_assert(sizeof(ConnectionLayout) == sizeof(QObjectPrivate::Connection));
static_assert(sizeof(ConnectionDataLayout) == sizeof(QObjectPrivate::ConnectionData));
static_assert(sizeof(SignalVectorLayout) == sizeof(QObjectPrivate::SignalVector));
static_assert(sizeof(ConnectionListLayout) == sizeof(QObjectPrivate::ConnectionList));

namespace {

/// @brief The distance from @p base to @p field, in bytes.
std::ptrdiff_t offsetIn(const void *base, const void *field)
{
    return static_cast<const char *>(field) - static_cast<const char *>(base);
}

/// @brief The first connection of objectNameChanged() of @p sender.
QObjectPrivate::Connection *firstConnection(const QObject *sender)
{
    const int index = QMetaObjectPrivate::signalOffset(&QObject::staticMetaObject)
            + QMetaMethod::fromSignal(&QObject::objectNameChanged).methodIndex()
            - QObject::staticMetaObject.methodOffset();
    const QObjectPrivate::ConnectionData *data =
            QObjectPrivate::get(sender)->connections.loadRelaxed();
    return data->signalVector.loadRelaxed()->at(index).first.loadRelaxed();
}

} // namespace

TEST(ConnectionsLayout, QObjectPrivatesFieldsAreWhereSondeReadsThem)
{
    const QObject object;
    const QObjectPrivate *d = QObjectPrivate::get(&object);
    EXPECT_EQ(offsetIn(d, &d->threadData), Sonde::Detail::kThreadDataOffset);
    EXPECT_EQ(offsetIn(d, &d->connections), Sonde::Detail::kConnectionsOffset);
}

// Design 0194: the extra data and its event filters are where Sonde reads them.
TEST(ConnectionsLayout, TheEventFiltersAreWhereSondeReadsThem)
{
    QObject object;
    QObject filter;
    object.installEventFilter(&filter);
    const QObjectPrivate *d = QObjectPrivate::get(&object);
    EXPECT_EQ(offsetIn(d, static_cast<const void *>(&d->extraData)),
              Sonde::Detail::kExtraDataOffset);
    ASSERT_NE(d->extraData, nullptr);
    EXPECT_EQ(offsetIn(d->extraData, &d->extraData->eventFilters),
              Sonde::Detail::kEventFiltersOffset);
}

TEST(ConnectionsLayout, AConnectionsFieldsAreWhereSondeReadsThem)
{
    QObject sender;
    const QObject receiver;
    QObject::connect(&sender, &QObject::objectNameChanged, &receiver, &QObject::deleteLater,
                     Qt::QueuedConnection);
    const QObjectPrivate::ConnectionData *data =
            QObjectPrivate::get(&sender)->connections.loadRelaxed();
    EXPECT_EQ(offsetIn(data, &data->ref), offsetof(ConnectionDataLayout, ref));
    EXPECT_EQ(offsetIn(data, &data->signalVector), offsetof(ConnectionDataLayout, signalVector));
    QObjectPrivate::SignalVector *vector = data->signalVector.loadRelaxed();
    EXPECT_EQ(offsetIn(vector, &vector->allocated), offsetof(SignalVectorLayout, allocated));
    EXPECT_EQ(offsetIn(vector + 1, &vector->at(-1)), 0);

    QObjectPrivate::Connection *c = firstConnection(&sender);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(offsetIn(c, &c->nextConnectionList), offsetof(ConnectionLayout, nextConnectionList));
    EXPECT_EQ(offsetIn(c, &c->receiver), offsetof(ConnectionLayout, receiver));
    EXPECT_EQ(offsetIn(c, &c->receiverThreadData), offsetof(ConnectionLayout, receiverThreadData));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): where Qt's union is
    EXPECT_EQ(offsetIn(c, static_cast<const void *>(&c->slotObj)),
              offsetof(ConnectionLayout, slotObjOrCallFunction));
    EXPECT_EQ(offsetIn(c, &c->method_offset),
              offsetof(ConnectionLayout, tail) + offsetof(ConnectionTail, methodOffset));
    EXPECT_EQ(offsetIn(c, &c->method_relative),
              offsetof(ConnectionLayout, tail) + offsetof(ConnectionTail, methodRelative));

    // The bit-fields, by value.
    ConnectionTail tail{ };
    std::memcpy(&tail, reinterpret_cast<const char *>(c) + offsetof(ConnectionLayout, tail),
                sizeof(tail));
    EXPECT_EQ(tail.signalIndex, c->signal_index);
    EXPECT_EQ(tail.connectionType, c->connectionType);
    EXPECT_EQ(tail.isSlotObject, c->isSlotObject);
    EXPECT_EQ(tail.isSingleShot, c->isSingleShot);
    EXPECT_EQ(tail.connectionType, Qt::QueuedConnection);
    EXPECT_EQ(tail.isSlotObject, 1);
}

TEST(ConnectionsLayout, ASingleShotMethodConnectionsBitsReadBack)
{
    const QObject sender;
    const QObject receiver;
    // Qt documents combining the two, though the sum isn't one of the enum's values.
    // NOLINTBEGIN(clang-analyzer-optin.core.EnumCastOutOfRange)
    const auto type =
            static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection);
    // NOLINTEND(clang-analyzer-optin.core.EnumCastOutOfRange)
    QObject::connect(&sender, SIGNAL(objectNameChanged(QString)), &receiver, SLOT(deleteLater()),
                     type);
    QObjectPrivate::Connection *c = firstConnection(&sender);
    ASSERT_NE(c, nullptr);
    ConnectionTail tail{ };
    std::memcpy(&tail, reinterpret_cast<const char *>(c) + offsetof(ConnectionLayout, tail),
                sizeof(tail));
    EXPECT_EQ(tail.connectionType, Qt::DirectConnection);
    EXPECT_EQ(tail.isSlotObject, 0);
    EXPECT_EQ(tail.isSingleShot, 1);
    EXPECT_EQ(tail.methodOffset + tail.methodRelative, c->method());
}
