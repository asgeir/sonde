// QML in a QQuickWidget (design 0065): its items in the tree below the widget, placed in
// the widget's window, driven through the widget, and found at a point.

#include "guifixture.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImage>
#include <QtQml/QQmlProperty>
#include <QtQuick/QQuickItem>
#include <QtQuickWidgets/QQuickWidget>
#include <QtWidgets/QVBoxLayout>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The QML: a button-like rectangle that counts clicks, and a text input below it.
constexpr const char *kQml = R"(
import QtQuick
Rectangle {
    objectName: "qwRoot"
    property int clicks: 0
    width: 220; height: 120
    color: "white"
    Rectangle {
        objectName: "qwButton"
        x: 20; y: 10; width: 100; height: 30
        color: "lightgray"
        MouseArea { anchors.fill: parent; onClicked: parent.parent.clicks++ }
    }
    Rectangle {
        x: 20; y: 60; width: 160; height: 30
        border.width: 1
        TextInput { objectName: "qwField"; anchors.fill: parent; anchors.margins: 4 }
    }
}
)";

/// @brief A widgets window, "Embedding Window": a label above a QQuickWidget, "qwView",
///        that shows kQml.
class QuickWidgetTest : public GuiTest
{
protected:
    /// @brief The fixture's windows, then this one.
    void SetUp() override
    {
        GuiTest::SetUp();
        ASSERT_TRUE(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("Embedded.qml"));
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(kQml);
        file.close();

        window = std::make_unique<QWidget>();
        window->setObjectName(QStringLiteral("embeddingWindow"));
        window->setWindowTitle(QStringLiteral("Embedding Window"));
        auto *layout = new QVBoxLayout(window.get());
        layout->addWidget(new QLabel(QStringLiteral("Above the QML")));
        view = new QQuickWidget;
        view->setObjectName(QStringLiteral("qwView"));
        view->setResizeMode(QQuickWidget::SizeViewToRootObject);
        view->setSource(QUrl::fromLocalFile(path));
        ASSERT_EQ(view->status(), QQuickWidget::Ready);
        layout->addWidget(view);
        window->show();
        window->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(window.get()));
        (void)QTest::qWaitForWindowActive(window.get(), 1000); // best effort on offscreen
        root = view->rootObject();
        ASSERT_NE(root, nullptr);
    }

    /// @brief Closes it, before the fixture's.
    void TearDown() override
    {
        window.reset();
        GuiTest::TearDown();
    }

    /// @brief The item called @p objectName in the QML.
    QQuickItem *item(const QString &objectName) const
    {
        return root->findChild<QQuickItem *>(objectName);
    }

    bool withQuick() const override { return false; }

    QTemporaryDir dir; ///< Holds the QML file.
    std::unique_ptr<QWidget> window; ///< The widgets window.
    QQuickWidget *view = nullptr; ///< The QQuickWidget in it.
    QQuickItem *root = nullptr; ///< Its root item.
};

} // namespace

TEST_F(QuickWidgetTest, ItsItemsAreBelowItInTheTree)
{
    EXPECT_TRUE(ObjectTree::children(view).contains(root));
    EXPECT_EQ(ObjectTree::find(QStringLiteral("qwView/qwButton")),
              static_cast<QObject *>(item(QStringLiteral("qwButton"))));
    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("root"), QStringLiteral("qwView") } });
    EXPECT_TRUE(t.contains(QStringLiteral("#qwRoot"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("#qwField"))) << t.toStdString();
    // The hidden window the scene renders in isn't shown.
    EXPECT_FALSE(t.contains(QStringLiteral("Offscreen"))) << t.toStdString();
}

TEST_F(QuickWidgetTest, AnItemIsPlacedInTheWidgetsWindow)
{
    const auto where = Gui::objectGeometry(item(QStringLiteral("qwButton")));
    ASSERT_TRUE(where) << where.error().message.toStdString();
    EXPECT_EQ(where->window, window->windowHandle());
    const QPoint origin = view->mapTo(window.get(), QPoint(0, 0));
    EXPECT_EQ(where->rect, QRectF(origin + QPoint(20, 10), QSizeF(100, 30)));
}

TEST_F(QuickWidgetTest, AClickReachesTheItemThroughTheWidget)
{
    const QString said = text(QStringLiteral("input_click"),
                              { { QStringLiteral("object"), QStringLiteral("qwButton") } });
    EXPECT_EQ(QQmlProperty::read(root, QStringLiteral("clicks")).toInt(), 1) << said.toStdString();
    EXPECT_TRUE(said.contains(QStringLiteral("QQuickWidget#qwView"))) << said.toStdString();
}

TEST_F(QuickWidgetTest, TypingReachesTheFocusedItem)
{
    text(QStringLiteral("input_text"),
         { { QStringLiteral("object"), QStringLiteral("qwField") },
           { QStringLiteral("text"), QStringLiteral("hi") } });
    EXPECT_EQ(item(QStringLiteral("qwField"))->property("text").toString(), QStringLiteral("hi"));
    const QList<FocusStep> chain = Gui::focusChain();
    ASSERT_FALSE(chain.isEmpty());
    EXPECT_EQ(chain.constLast().object, static_cast<QObject *>(item(QStringLiteral("qwField"))));
}

TEST_F(QuickWidgetTest, WhatIsAtAPointIsTheItem)
{
    // The deepest item there: the MouseArea that fills the button.
    const QPoint origin = view->mapTo(window.get(), QPoint(0, 0));
    const auto *hit = qobject_cast<QQuickItem *>(
            Gui::objectAt(window->windowHandle(), QPointF(origin + QPoint(30, 20))));
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->parentItem(), item(QStringLiteral("qwButton")));
    // object_at's ancestors go on from the root item through the widget to its window.
    const QPoint at = origin + QPoint(30, 20);
    const QString t = text(QStringLiteral("object_at"),
                           { { QStringLiteral("x"), at.x() }, { QStringLiteral("y"), at.y() } });
    const auto rootAt = t.indexOf(QStringLiteral("#qwRoot"));
    const auto viewAt = t.indexOf(QStringLiteral("QQuickWidget#qwView"));
    const auto windowAt = t.indexOf(QStringLiteral("#embeddingWindow"));
    EXPECT_TRUE(rootAt > 0 && viewAt > rootAt && windowAt > viewAt) << t.toStdString();
    // Outside it, the widgets answer as before.
    auto *label = window->findChild<QLabel *>();
    EXPECT_EQ(Gui::objectAt(window->windowHandle(),
                            QPointF(label->mapTo(window.get(), QPoint(2, 2)))),
              static_cast<QObject *>(label));
}

TEST_F(QuickWidgetTest, AnItemsScreenshotIsCutFromTheWindow)
{
    const QJsonObject r = call(QStringLiteral("window_screenshot"),
                               { { QStringLiteral("object"), QStringLiteral("qwButton") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("100x30"))) << resultText(r).toStdString();
    QImage image;
    const QJsonArray content = r.value(QStringLiteral("content")).toArray();
    for (const QJsonValue part : content) {
        const QJsonObject o = part.toObject();
        if (o.value(QStringLiteral("type")).toString() == QStringLiteral("image")) {
            image.loadFromData(
                    QByteArray::fromBase64(o.value(QStringLiteral("data")).toString().toLatin1()));
        }
    }
    ASSERT_FALSE(image.isNull());
    // The button's own grey, not the white around it or the label above.
    EXPECT_EQ(image.pixelColor(image.width() / 2, image.height() / 2),
              QColor::fromString("lightgray")); // CSS, #d3d3d3
}
