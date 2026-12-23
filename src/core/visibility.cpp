/// @file visibility.cpp
/// @brief Private: what signal_watch and the `windows` source say in the same words (design
///        0151).

#include "visibility_p.h"

namespace Sonde::Detail {

QString visibilityWord(VisibilityChange::What what)
{
    switch (what) {
    case VisibilityChange::What::Shown:
        return QStringLiteral("shown");
    case VisibilityChange::What::Hidden:
        return QStringLiteral("hidden");
    case VisibilityChange::What::Deleted:
        break;
    }
    return QStringLiteral("deleted");
}

QString visibilityText(const VisibilityChange &change)
{
    QString text = change.description + QLatin1Char(' ') + visibilityWord(change.what);
    if (change.later)
        text += QStringLiteral(" from the event loop (deleteLater())");
    if (change.parentHidden)
        text += QStringLiteral(" (what it is in is hidden)");
    return text;
}

} // namespace Sonde::Detail
