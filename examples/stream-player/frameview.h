#pragma once

/// @file frameview.h
/// @brief A Qt Quick item that shows a session's video.

#include <QtCore/QPointer>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickPaintedItem>

namespace Player {

class Renderer;

/// @brief Shows the frame a session's renderer has, scaled to fit.
class FrameView : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *renderer READ renderer WRITE setRenderer NOTIFY rendererChanged)

public:
    /// @brief An empty view.
    explicit FrameView(QQuickItem *parent = nullptr);

    /// @brief The renderer it shows.
    QObject *renderer() const;
    /// @brief Shows @p renderer's frames.
    void setRenderer(QObject *renderer);

    /// @brief Draws the frame.
    void paint(QPainter *painter) override;

Q_SIGNALS:
    /// @brief The renderer changed.
    void rendererChanged();

private:
    QPointer<Renderer> m_renderer; ///< Whose frames.
};

} // namespace Player
