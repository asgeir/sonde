/// @file shownactions.cpp
/// @brief The actions a widget shows (see shownactions_p.h).

#include "shownactions_p.h"

#include <QtCore/QList>
#include <QtCore/QMutex>
#include <QtCore/QThread>

namespace Sonde::ShownActions {

namespace {

/// @brief The resolvers, and their lock: integrations register them, tools read them.
struct Resolvers
{
    QMutex mutex; ///< Guards the rest.
    QList<Resolver> list; ///< In the order added.
    OnScreenTest onScreen; ///< Whether an action is on screen, if set.
};

/// @brief The one set of resolvers.
Resolvers &resolvers()
{
    static Resolvers r;
    return r;
}

} // namespace

void addResolver(Resolver resolver)
{
    const QMutexLocker lock(&resolvers().mutex);
    resolvers().list.append(std::move(resolver));
}

QObjectList forObject(const QObject *object)
{
    QList<Resolver> list;
    {
        const QMutexLocker lock(&resolvers().mutex);
        list = resolvers().list;
    }
    QObjectList actions;
    for (const Resolver &r : std::as_const(list))
        actions << r(object);
    return actions;
}

void setOnScreenTest(OnScreenTest test)
{
    const QMutexLocker lock(&resolvers().mutex);
    resolvers().onScreen = std::move(test);
}

std::optional<bool> onScreen(QObject *object)
{
    if (object->thread() != QThread::currentThread())
        return std::nullopt;
    OnScreenTest test;
    {
        const QMutexLocker lock(&resolvers().mutex);
        test = resolvers().onScreen;
    }
    return test ? test(object) : std::nullopt;
}

} // namespace Sonde::ShownActions
