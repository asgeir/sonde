#pragma once

/// @file shownactions_p.h
/// @brief Private: the actions a widget shows (QWidget::actions()), for action_list to
///        list, and an id to find, actions whose owner isn't in the object tree, such as
///        those of KDE's KActionCollection, a QObject with no parent. Sonde::Core doesn't
///        know widgets, so the integration says.

#include <sonde/sonde_core_export.h>

#include <QtCore/QObjectList>

#include <functional>

namespace Sonde::ShownActions {

/// @brief The actions @p object shows, or an empty list.
using Resolver = std::function<QObjectList(const QObject *object)>;

/// @brief Adds a resolver; every resolver's actions are used.
SONDE_CORE_EXPORT void addResolver(Resolver resolver);

/// @brief The actions @p object shows, from every resolver.
SONDE_CORE_EXPORT QObjectList forObject(const QObject *object);

} // namespace Sonde::ShownActions
