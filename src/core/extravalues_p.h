#pragma once

/// @file extravalues_p.h
/// @brief Private: values that say what an object shows but aren't properties, such as a
///        QStatusBar's message, for the comparisons after an input and state_snapshot.

#include <sonde/sonde_core_export.h>

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>

#include <functional>
#include <utility>

namespace Sonde::Detail {

/// @brief An object's values that aren't properties, by name; none for most objects.
using ExtraValues = std::function<QList<std::pair<QString, QString>>(const QObject *)>;

/// @brief Sets where the comparisons get such values, for the Widgets integration, which
///        knows the classes. On the GUI thread, where the comparisons run.
SONDE_CORE_EXPORT void setExtraValues(ExtraValues values);

} // namespace Sonde::Detail
