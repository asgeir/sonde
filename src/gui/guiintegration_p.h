#pragma once

/// @file guiintegration_p.h
/// @brief Private: hit-testing through windows drawn inside an object, such as a
///        QQuickWidget's scene (design 0065), one level at a time.

#include <QtCore/QList>
#include <QtCore/QPointF>

QT_BEGIN_NAMESPACE
class QObject;
class QWindow;
QT_END_NAMESPACE

namespace Sonde::Gui::Detail {

/// @brief What is at @p pos in @p window, then in each window drawn inside the object found
///        (GuiIntegration::embeddedWindow()), outermost first. The last is what
///        Gui::objectAt() answers; the one before it draws the window the last is in, so it
///        stands above the last one's topmost ancestor. Empty if nothing is there.
QList<QObject *> hitsAt(QWindow *window, const QPointF &pos);

} // namespace Sonde::Gui::Detail
