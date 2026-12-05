/// @file frameview.cpp
/// @brief A Qt Quick item that shows a session's video.

#include "frameview.h"

#include "stages.h"

#include <QtGui/QPainter>

namespace Player {

FrameView::FrameView(QQuickItem *parent) : QQuickPaintedItem(parent) { }

QObject *FrameView::renderer() const
{
    return m_renderer;
}

void FrameView::setRenderer(QObject *renderer)
{
    auto *r = qobject_cast<Renderer *>(renderer);
    if (r == m_renderer)
        return;
    if (m_renderer)
        disconnect(m_renderer, nullptr, this, nullptr);
    m_renderer = r;
    if (r != nullptr)
        connect(r, &Renderer::frameChanged, this, [this] { update(); });
    Q_EMIT rendererChanged();
    update();
}

void FrameView::paint(QPainter *painter)
{
    painter->fillRect(boundingRect(), Qt::black);
    if (!m_renderer)
        return;
    const QImage frame = m_renderer->frame();
    if (frame.isNull())
        return;
    const QSizeF size = frame.size().scaled(boundingRect().size().toSize(), Qt::KeepAspectRatio);
    const QRectF target((width() - size.width()) / 2, (height() - size.height()) / 2, size.width(),
                        size.height());
    painter->drawImage(target, frame);
}

} // namespace Player
