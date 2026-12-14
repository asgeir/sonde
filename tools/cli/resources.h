#pragma once

/// @file resources.h
/// @brief `sonde resources` and `sonde read URI` (design 0112): an application's resources,
///        and its resource templates, from the command line.

#include "client.h"

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>

namespace Sonde::Cli {

/// @brief What a resources/read result gave, once its binary contents are saved.
struct ResourceOutput
{
    QStringList lines; ///< The text items, and a line for each file saved, in order.
    QStringList files; ///< The files the binary items were saved to.
};

/// @brief The extension a file of MIME type @p mimeType is saved with: the type's preferred
///        suffix, "bin" if it has none or isn't known.
QString extensionFor(const QString &mimeType);

/// @brief Saves the binary (`blob`) items of resources/read result @p result to files (the
///        first to @p file, if given, else each to sonde-N in the directory @p dir gives,
///        asked only if there is one), and collects what to print (design 0112, D2). With
///        more than one item, each is introduced by a line with its URI and MIME type.
ResourceOutput saveResourceContents(const QJsonObject &result, const QString &file,
                                    const std::function<QString()> &dir);

/// @brief The URIs of the resources @p client lists, following every page.
QStringList resourceUris(Client &client);

/// @brief `sonde resources` or `sonde read` (@p command), with the arguments after it in
///        @p rest.
void resourcesCommand(const Options &options, const QString &command, const QStringList &rest);

} // namespace Sonde::Cli
