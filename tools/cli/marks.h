#pragma once

/// @file marks.h
/// @brief `sonde marks` (design 0068): timing marks from one or more applications, matched
///        by id, and the time each leg of a round trip took.

#include "client.h"

#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Sonde::Cli {

/// @brief `sonde marks [APP...] --legs A,B,... [--for SECONDS] [--json]`.
void marksCommand(const Options &options, const QStringList &args);

} // namespace Sonde::Cli
