#pragma once

/// @file symbolize.h
/// @brief `sonde symbolize`: names the frames of stack samples that the application could
///        not name itself (design 0016).

#include "client.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Sonde::Cli {

/// @brief What the file at @p path says about its build: its build ID (the ELF build ID or
///        the Mach-O UUID, as the application reports them) and, for an ELF executable that
///        isn't position-independent, the address it is linked at.
struct BinaryFacts
{
    QString buildId; ///< Empty if the file has none, or can't be read.
    quint64 linkedBase = 0; ///< Added to module offsets to get the file's addresses.
    bool readable = false; ///< Whether the file could be read at all.
    /// Whether it has a full symbol table. A stripped ELF file has only its exported symbols,
    /// so a name found for an address without a source line is only the nearest exported
    /// function before it, often the wrong one.
    bool symbolTable = true;
};

/// @brief Reads the facts of the binary at @p path.
BinaryFacts binaryFacts(const QString &path);

/// @brief The stalls in @p json: every object with "samples" and "modules" arrays, however
///        deep, with a title for each (from the event around it, if any).
QList<std::pair<QString, QJsonObject>> findStalls(const QJsonValue &json);

/// @brief @p status, `app_status`'s structured content, with every recent stall's samples:
///        it has those of one stall only, and @p events, `event_read`'s reply for the last
///        stalls, has them all (design 0152). Without events, @p status as it is.
QJsonObject withRecentStalls(QJsonObject status, const QJsonObject &events);

/// @brief Of @p stalls, as findStalls() gives them, the one in progress, or else the newest;
///        empty if there is none (design 0149).
QList<std::pair<QString, QJsonObject>>
lastStall(const QList<std::pair<QString, QJsonObject>> &stalls);

/// @brief @p samples with the library frames that have got their names since folded too, as
///        the application folds those it can name (designs 0085 and 0149).
QJsonArray foldedAgain(QJsonArray samples, const QJsonArray &modules);

/// @brief Names the unnamed frames of @p stall ("samples" and "modules") with the platform's
///        tools, after checking each module's build ID against its file. Adds a line to
///        @p notes for each module it couldn't check or name.
QJsonObject nameFrames(QJsonObject stall, QStringList &notes);

/// @brief `sonde symbolize [FILE] [--last] [--json]`: the stalls in FILE ('-' for standard input),
///        or the application's current and recent stalls, with their frames named.
void symbolizeCommand(const Options &options, const QStringList &args);

} // namespace Sonde::Cli
