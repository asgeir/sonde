#pragma once

/// @file shownactions_p.h
/// @brief Private: the actions a widget shows (QWidget::actions()), for action_list to
///        list, and an id to find, actions whose owner isn't in the object tree, such as
///        those of KDE's KActionCollection, a QObject with no parent; and whether an action
///        is on screen now, for a spec that matches several (design 0145). Sonde::Core
///        doesn't know widgets or actions, so the integration and Sonde::Gui say.

#include <sonde/sonde_core_export.h>

#include <QtCore/QObjectList>

#include <functional>
#include <optional>

namespace Sonde::ShownActions {

/// @brief The actions @p object shows, or an empty list.
using Resolver = std::function<QObjectList(const QObject *object)>;

/// @brief Adds a resolver; every resolver's actions are used.
SONDE_CORE_EXPORT void addResolver(Resolver resolver);

/// @brief The actions @p object shows, from every resolver.
SONDE_CORE_EXPORT QObjectList forObject(const QObject *object);

/// @brief Whether @p object, an action, is on screen now, in an open menu, a menu bar or as
///        a button; nullopt if it isn't an action. Called only on the GUI thread, for its
///        objects.
using OnScreenTest = std::function<std::optional<bool>(QObject *object)>;

/// @brief Sets the test onScreen() asks, in place of any set before (design 0145).
SONDE_CORE_EXPORT void setOnScreenTest(OnScreenTest test);

/// @brief What the test says of @p object; nullopt without a test, or for an object of
///        another thread.
SONDE_CORE_EXPORT std::optional<bool> onScreen(QObject *object);

} // namespace Sonde::ShownActions
