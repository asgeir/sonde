#pragma once

/// @file reproscript_p.h
/// @brief Private: a line of a repro script that the hand-over's event shares.

#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonObject>
#include <QtCore/QString>

namespace Sonde::Detail {

/// @brief The script line for a recorded click on a view's cell, whose @p args name the view
///        and the cell: a cell has no object to name, so it finds the cell, then clicks there.
SONDE_CORE_EXPORT QString cellClickLine(QJsonObject args);

} // namespace Sonde::Detail
