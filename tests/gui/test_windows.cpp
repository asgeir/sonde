// app_info, window_list, screenshot, object_at, window lookup and the
// generic (non-widget, non-Quick) code paths.

#include "guifixture.h"

#include <sonde/guiintegration.h>
#include <sonde/instance.h>
#include <sonde/logeventsource.h>
#include <sonde/objecttree.h>

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QRasterWindow>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Decodes the first image block of a tool result.
QImage imageOf(const QJsonObject &result, QString *mime = nullptr)
{
    for (const auto &c : result.value(QStringLiteral("content")).toArray()) {
        const QJsonObject o = c.toObject();
        if (o.value(QStringLiteral("type")).toString() == QLatin1StringView("image")) {
            if (mime)
                *mime = o.value(QStringLiteral("mimeType")).toString();
            return QImage::fromData(
                    QByteArray::fromBase64(o.value(QStringLiteral("data")).toString().toLatin1()));
        }
    }
    return { };
}

/// @brief A plain QRasterWindow, handled by no integration.
class PlainWindow : public QRasterWindow
{
protected:
    /// @brief Fills the window with blue.
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QPainter p(this);
        p.fillRect(QRect(QPoint(0, 0), size()), Qt::blue);
    }
};

/// @brief An integration that implements nothing, to exercise the defaults.
class NullIntegration : public GuiIntegration
{
public:
    /// @brief Integration name.
    QString name() const override { return QStringLiteral("null"); }
};

} // namespace

TEST_F(GuiTest, AppInfo)
{
    const QJsonObject info =
            call(QStringLiteral("app_info")).value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(info.value(QStringLiteral("applicationName")).toString(),
              QStringLiteral("sonde-gui-tests"));
    EXPECT_EQ(info.value(QStringLiteral("platform")).toString(), QGuiApplication::platformName());
    EXPECT_FALSE(info.value(QStringLiteral("screens")).toArray().isEmpty());
    EXPECT_TRUE(info.contains(QStringLiteral("focusObject")));
    // Which build this is (design 0018).
    EXPECT_EQ(info.value(QStringLiteral("executable")).toString(),
              QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath());
    EXPECT_EQ(info.value(QStringLiteral("workingDirectory")).toString(), QDir::currentPath());
    EXPECT_EQ(info.value(QStringLiteral("instance")).toString(), instanceKey());
    EXPECT_EQ(info.value(QStringLiteral("endpoints")).toObject().value(QStringLiteral("local")),
              server.localServerName());
}

TEST_F(GuiTest, ListWindows)
{
    QJsonArray wins = call(QStringLiteral("window_list"))
                              .value(QStringLiteral("structuredContent"))
                              .toObject()
                              .value(QStringLiteral("windows"))
                              .toArray();
    QStringList titles;
    for (const auto &w : wins)
        titles << w.toObject().value(QStringLiteral("title")).toString();
    EXPECT_TRUE(titles.contains(QStringLiteral("Form Window")));
    EXPECT_TRUE(titles.contains(QStringLiteral("Quick Window")));
    for (const auto &w : wins) {
        const QJsonObject o = w.toObject();
        if (o.value(QStringLiteral("title")).toString() == QLatin1StringView("Form Window")) {
            EXPECT_EQ(o.value(QStringLiteral("class")).toString(), QStringLiteral("QWidget"));
            EXPECT_EQ(o.value(QStringLiteral("objectName")).toString(), QStringLiteral("form"));
            EXPECT_TRUE(o.contains(QStringLiteral("object")));
        }
    }

    QWidget hidden;
    hidden.setWindowTitle(QStringLiteral("Hidden"));
    hidden.winId(); // create the QWindow without showing it
    wins = call(QStringLiteral("window_list"), { { QStringLiteral("includeHidden"), true } })
                   .value(QStringLiteral("structuredContent"))
                   .toObject()
                   .value(QStringLiteral("windows"))
                   .toArray();
    bool sawHidden = false;
    for (const auto &w : wins) {
        sawHidden |= w.toObject().value(QStringLiteral("title")).toString()
                == QLatin1StringView("Hidden");
    }
    EXPECT_TRUE(sawHidden);
}

TEST_F(GuiTest, ScreenshotOfWindow)
{
    QString mime;
    const QJsonObject r = call(QStringLiteral("window_screenshot"),
                               { { QStringLiteral("window"), QStringLiteral("Form Window") } });
    const QImage img = imageOf(r, &mime);
    EXPECT_EQ(mime, QStringLiteral("image/png"));
    EXPECT_EQ(img.size(), form->size());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Image pixels are window coordinates")));
    // Under the default size: not scaled, so no hint (design 0045).
    EXPECT_FALSE(resultText(r).contains(QStringLiteral("Scaled to")));
}

TEST_F(GuiTest, ScreenshotOfALargeWindowIsSmallerByDefault)
{
    PlainWindow large;
    large.setTitle(QStringLiteral("Large Window"));
    large.resize(1280, 640);
    large.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&large));
    ASSERT_EQ(large.size(), QSize(1280, 640));

    QJsonObject r = call(QStringLiteral("window_screenshot"),
                         { { QStringLiteral("window"), QStringLiteral("Large Window") } });
    EXPECT_EQ(imageOf(r).size(), QSize(1024, 512));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral(
            "Scaled to 80%: pass maxSize (up to 1568), or object to crop, for detail.")))
            << resultText(r).toStdString();

    r = call(QStringLiteral("window_screenshot"),
             { { QStringLiteral("window"), QStringLiteral("Large Window") },
               { QStringLiteral("maxSize"), 1568 } });
    EXPECT_EQ(imageOf(r).size(), QSize(1280, 640));
    EXPECT_FALSE(resultText(r).contains(QStringLiteral("Scaled to")))
            << resultText(r).toStdString();
}

TEST_F(GuiTest, ScreenshotNamesPopupsInTheirOwnWindow)
{
    auto *combo = new QComboBox(form.get());
    combo->setObjectName(QStringLiteral("combo"));
    combo->addItems({ QStringLiteral("Default"), QStringLiteral("Harder") });
    combo->show();
    const QString closed =
            resultText(call(QStringLiteral("window_screenshot"),
                            { { QStringLiteral("window"), QStringLiteral("form") } }));
    EXPECT_FALSE(closed.contains(QStringLiteral("Not in this image"))) << closed.toStdString();

    combo->showPopup();
    QWidget *popupList = combo->view()->window();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(popupList));
    const QString open = resultText(call(QStringLiteral("window_screenshot"),
                                         { { QStringLiteral("window"), QStringLiteral("form") } }));
    const QString id = ObjectTree::idFor(popupList->windowHandle());
    EXPECT_TRUE(open.contains(QStringLiteral("Not in this image: an open popup of ")
                              + ObjectTree::describeBrief(combo)))
            << open.toStdString();
    EXPECT_TRUE(open.contains(QStringLiteral("window \"%1\"").arg(id))) << open.toStdString();
    EXPECT_FALSE(
            imageOf(call(QStringLiteral("window_screenshot"), { { QStringLiteral("window"), id } }))
                    .isNull());
    combo->hidePopup();
}

TEST_F(GuiTest, ScreenshotJpegScaledAndCropped)
{
    QString mime;
    QJsonObject r = call(QStringLiteral("window_screenshot"),
                         { { QStringLiteral("window"), QStringLiteral("form") },
                           { QStringLiteral("format"), QStringLiteral("jpeg") },
                           { QStringLiteral("quality"), 50 },
                           { QStringLiteral("maxSize"), 240 } });
    QImage img = imageOf(r, &mime);
    EXPECT_EQ(mime, QStringLiteral("image/jpeg"));
    EXPECT_EQ(img.height(), 240);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Window coordinate =")));

    r = call(QStringLiteral("window_screenshot"),
             { { QStringLiteral("object"), QStringLiteral("button") } });
    img = imageOf(r);
    EXPECT_EQ(img.size(), button->size());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("QPushButton#button")));
}

TEST_F(GuiTest, AScreenshotOfARegionIsAtTheWindowsDevicePixels)
{
    // Design 0182: a rectangle, or an object with a margin, at the window's own pixels; cut
    // to the window's edge, saying so; refused wholly outside, or half given.
    const double dpr = form->devicePixelRatio();
    QJsonObject r = call(QStringLiteral("window_screenshot"),
                         { { QStringLiteral("window"), QStringLiteral("form") },
                           { QStringLiteral("x"), 2 },
                           { QStringLiteral("y"), 3 },
                           { QStringLiteral("width"), 10 },
                           { QStringLiteral("height"), 8 } });
    EXPECT_EQ(imageOf(r).size(), QSize(qRound(10 * dpr), qRound(8 * dpr)));
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("Region (2, 3) 10 × 8 of ")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral("Window coordinate = (2 + px / %1, 3 + py / %1)").arg(dpr)))
            << resultText(r).toStdString();

    const QRect around = QRect(button->mapTo(form.get(), QPoint(0, 0)), button->size())
                                 .adjusted(-2, -2, 2, 2)
                                 .intersected(form->rect());
    r = call(QStringLiteral("window_screenshot"),
             { { QStringLiteral("object"), QStringLiteral("button") },
               { QStringLiteral("margin"), 2 } });
    EXPECT_EQ(imageOf(r).size(), around.size() * dpr);
    EXPECT_TRUE(resultText(r).contains(ObjectTree::describe(button) + " and 2 px around it, "))
            << resultText(r).toStdString();

    // Past the right edge: cut to it.
    r = call(QStringLiteral("window_screenshot"),
             { { QStringLiteral("window"), QStringLiteral("form") },
               { QStringLiteral("x"), form->width() - 5 },
               { QStringLiteral("y"), 0 },
               { QStringLiteral("width"), 50 },
               { QStringLiteral("height"), 4 } });
    EXPECT_EQ(imageOf(r).size(), QSize(qRound(5 * dpr), qRound(4 * dpr)));
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral("\nCut to the window's edge: the region asked was (%1, 0) 50 × 4.")
                    .arg(form->width() - 5)))
            << resultText(r).toStdString();

    const auto refused = [this](const QJsonObject &args) {
        const QJsonObject reply = call(QStringLiteral("window_screenshot"), args);
        EXPECT_TRUE(reply.value(QStringLiteral("isError")).toBool())
                << resultText(reply).toStdString();
        return resultText(reply);
    };
    EXPECT_TRUE(refused({ { QStringLiteral("window"), QStringLiteral("form") },
                          { QStringLiteral("x"), 9000 },
                          { QStringLiteral("y"), 0 },
                          { QStringLiteral("width"), 5 },
                          { QStringLiteral("height"), 5 } })
                        .startsWith(QStringLiteral("The region (9000, 0) 5 × 5 is outside ")));
    EXPECT_EQ(refused({ { QStringLiteral("x"), 1 }, { QStringLiteral("y"), 1 } }),
              QStringLiteral("x, y, width and height go together: give all four, or none"));
    EXPECT_EQ(refused({ { QStringLiteral("margin"), 4 } }),
              QStringLiteral("margin is around object, or around x, y, width and height: give "
                             "one"));
    EXPECT_EQ(refused({ { QStringLiteral("object"), QStringLiteral("button") },
                        { QStringLiteral("x"), 1 },
                        { QStringLiteral("y"), 1 },
                        { QStringLiteral("width"), 1 },
                        { QStringLiteral("height"), 1 } }),
              QStringLiteral("Give x, y, width and height, or object, not both"));
    EXPECT_EQ(refused({ { QStringLiteral("x"), 1 },
                        { QStringLiteral("y"), 1 },
                        { QStringLiteral("width"), 0 },
                        { QStringLiteral("height"), 1 } }),
              QStringLiteral("width and height must be above 0"));
}

TEST_F(GuiTest, ScreenshotErrors)
{
    EXPECT_TRUE(fails(QStringLiteral("window_screenshot"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") } }));
    EXPECT_TRUE(fails(QStringLiteral("window_screenshot"),
                      { { QStringLiteral("object"), QStringLiteral("hiddenLabel") } }));
    EXPECT_TRUE(fails(QStringLiteral("window_screenshot"),
                      { { QStringLiteral("window"), QStringLiteral("No Such Window") } }));

    QWidget hidden;
    hidden.setWindowTitle(QStringLiteral("Hidden"));
    hidden.winId();
    EXPECT_TRUE(fails(QStringLiteral("window_screenshot"),
                      { { QStringLiteral("window"), ObjectTree::idFor(hidden.windowHandle()) } }));

    auto *zero = new QWidget(form.get());
    zero->setObjectName(QStringLiteral("zeroChild"));
    zero->setGeometry(0, 0, 0, 0);
    zero->show();
    EXPECT_TRUE(fails(QStringLiteral("window_screenshot"),
                      { { QStringLiteral("object"), QStringLiteral("zeroChild") } }));
}

TEST_F(GuiTest, AScreenshotOfAClippedObjectShowsItsVisiblePart)
{
    // A row narrower than the labels placed in it by hand (design 0066).
    auto *row = new QWidget(form.get());
    row->setObjectName(QStringLiteral("clipRow"));
    row->setGeometry(10, 400, 40, 20);
    auto *half = new QLabel(QStringLiteral("half"), row);
    half->setObjectName(QStringLiteral("halfShown"));
    half->setGeometry(20, 0, 40, 20);
    auto *gone = new QLabel(QStringLiteral("gone"), row);
    gone->setObjectName(QStringLiteral("allClipped"));
    gone->setGeometry(50, 0, 40, 20);
    row->show();

    const QJsonObject r = call(QStringLiteral("window_screenshot"),
                               { { QStringLiteral("object"), QStringLiteral("halfShown") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_EQ(imageOf(r).size(), QSize(20, 20)); // the visible part, not stretched
    const QString t = resultText(r);
    const QPoint visible = row->mapTo(form.get(), QPoint(20, 0));
    EXPECT_TRUE(t.contains(QStringLiteral("Window coordinate = (%1 + px / 1, %2 + py / 1)")
                                   .arg(visible.x())
                                   .arg(visible.y())))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Only 50% of it is visible, clipped by ")
                           + ObjectTree::idFor(row)))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("The whole object is 40x20 at (%1, %2)")
                                   .arg(visible.x())
                                   .arg(visible.y())))
            << t.toStdString();

    const QString none = text(QStringLiteral("window_screenshot"),
                              { { QStringLiteral("object"), QStringLiteral("allClipped") } });
    EXPECT_TRUE(none.contains(QStringLiteral("is entirely clipped by ") + ObjectTree::idFor(row)))
            << none.toStdString();

    const QString whole = text(QStringLiteral("window_screenshot"),
                               { { QStringLiteral("object"), QStringLiteral("clipRow") } });
    EXPECT_FALSE(whole.contains(QStringLiteral("visible"))) << whole.toStdString();
}

TEST_F(GuiTest, ObjectAtAPointOutsideTheWindowFails)
{
    // Outside, the window itself used to answer, as if hit (design 0066).
    const QJsonObject r = call(QStringLiteral("object_at"),
                               { { QStringLiteral("window"), QStringLiteral("form") },
                                 { QStringLiteral("x"), form->width() + 6 },
                                 { QStringLiteral("y"), 10 } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("is outside")))
            << resultText(r).toStdString();
    // It says where the window is, for a point taken from the screen (design 0099).
    const QPoint onScreen = form->windowHandle()->mapToGlobal(QPoint(0, 0));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("the window is at (%1, %2) on the screen")
                                               .arg(onScreen.x())
                                               .arg(onScreen.y())))
            << resultText(r).toStdString();
    EXPECT_TRUE(fails(QStringLiteral("object_at"),
                      { { QStringLiteral("window"), QStringLiteral("form") },
                        { QStringLiteral("x"), 10 },
                        { QStringLiteral("y"), -1 } }));
    // The window's pixels end before its width.
    EXPECT_TRUE(fails(QStringLiteral("object_at"),
                      { { QStringLiteral("window"), QStringLiteral("form") },
                        { QStringLiteral("x"), form->width() },
                        { QStringLiteral("y"), 10 } }));
}

TEST_F(GuiTest, AScreenshotOfAnObjectWithNoAreaSaysSo)
{
    // Inside the window, and cut off by nothing: it has nothing to show.
    auto *flat = new QWidget(form.get());
    flat->setObjectName(QStringLiteral("flatRow"));
    flat->setGeometry(10, 10, 40, 0);
    flat->show();
    const QString t = text(QStringLiteral("window_screenshot"),
                           { { QStringLiteral("object"), QStringLiteral("flatRow") } });
    EXPECT_TRUE(t.contains(QStringLiteral("has no area to show: it is 40x0"))) << t.toStdString();
}

TEST_F(GuiTest, ObjectAt)
{
    const QPoint center = button->mapTo(form.get(), button->rect().center());
    const QString t = text(QStringLiteral("object_at"),
                           { { QStringLiteral("window"), QStringLiteral("form") },
                             { QStringLiteral("x"), center.x() },
                             { QStringLiteral("y"), center.y() } });
    EXPECT_TRUE(t.startsWith(ObjectTree::idFor(button))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("geometry in window")));
    EXPECT_TRUE(t.contains(QStringLiteral("in ") + ObjectTree::idFor(form.get())));
    EXPECT_TRUE(fails(QStringLiteral("object_at"),
                      { { QStringLiteral("window"), QStringLiteral("nope") },
                        { QStringLiteral("x"), 1 },
                        { QStringLiteral("y"), 1 } }));
}

TEST_F(GuiTest, FindWindowVariants)
{
    QWindow *formWindow = form->windowHandle();
    EXPECT_EQ(Gui::findWindow(ObjectTree::idFor(formWindow)), formWindow);
    EXPECT_EQ(Gui::findWindow(QStringLiteral("form window")), formWindow);
    EXPECT_EQ(Gui::findWindow(QStringLiteral("form")), formWindow);
    EXPECT_EQ(Gui::findWindow(QStringLiteral("quickWin")), quick.get());
    EXPECT_EQ(Gui::findWindow(QStringLiteral("Quick Win")), quick.get());
    EXPECT_EQ(Gui::findWindow(QStringLiteral("check")), formWindow);
    EXPECT_EQ(Gui::findWindow(QStringLiteral("box")), quick.get());
    const auto hidden = Gui::findWindow(QStringLiteral("hiddenLabel"));
    ASSERT_FALSE(hidden);
    EXPECT_TRUE(hidden.error().message.contains(QStringLiteral("hidden")))
            << hidden.error().message.toStdString();
    const auto stale = Gui::findWindow(QStringLiteral("@0x1"));
    ASSERT_FALSE(stale);
    EXPECT_TRUE(stale.error().message.contains(QStringLiteral("Visible windows:")));
    EXPECT_FALSE(Gui::findWindow(QStringLiteral("zzz")));
    const auto any = Gui::findWindow(QString());
    ASSERT_TRUE(any);
    EXPECT_NE(*any, nullptr);
    // One id per window: the widget's, as the tree shows it, and the QWindow's still finds it
    // (design 0056).
    EXPECT_EQ(Gui::describeWindow(formWindow),
              ObjectTree::idFor(form.get()) + QStringLiteral(" QWidget \"Form Window\""));
    const auto byWidget = Gui::findWindow(ObjectTree::idFor(form.get()));
    ASSERT_TRUE(byWidget);
    EXPECT_EQ(*byWidget, formWindow);
    const auto byWindow = Gui::findWindow(ObjectTree::idFor(formWindow));
    ASSERT_TRUE(byWindow);
    EXPECT_EQ(*byWindow, formWindow);
}

TEST_F(GuiTest, PlainWindowUsesGenericPaths)
{
    Gui::registerIntegration(std::make_unique<NullIntegration>());
    Gui::registerIntegration(std::make_unique<NullIntegration>()); // replaced by name

    PlainWindow plain;
    plain.setObjectName(QStringLiteral("plainWindow"));
    plain.setTitle(QStringLiteral("Plain"));
    plain.resize(120, 80);
    plain.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&plain));

    const auto where = Gui::objectGeometry(&plain);
    ASSERT_TRUE(where);
    EXPECT_EQ(where->window, &plain);
    EXPECT_EQ(where->rect.size(), QSizeF(120, 80));
    QObject unrelated;
    const auto nowhere = Gui::objectGeometry(&unrelated);
    ASSERT_FALSE(nowhere);
    EXPECT_EQ(nowhere.error().kind, ErrorKind::Failed); // never NotHandled from Gui::
    EXPECT_EQ(Gui::objectForWindow(&plain), &plain); // no integration: the window itself
    EXPECT_EQ(Gui::objectAt(&plain, QPointF(5, 5)), nullptr);
    EXPECT_EQ(Gui::findWindow(QStringLiteral("plainWindow")), &plain);
    EXPECT_TRUE(ObjectTree::roots().contains(&plain));

    const QString t = text(QStringLiteral("object_at"),
                           { { QStringLiteral("window"), QStringLiteral("Plain") },
                             { QStringLiteral("x"), 5 },
                             { QStringLiteral("y"), 5 } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Nothing found")));

    // QScreen::grabWindow() fallback: either an image or a clear error.
    const auto grabbed = Gui::grabWindow(&plain);
    EXPECT_TRUE(grabbed || grabbed.error().message.contains(QStringLiteral("Could not grab")));
    const QJsonObject r = call(QStringLiteral("window_screenshot"),
                               { { QStringLiteral("window"), QStringLiteral("Plain") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool() || !imageOf(r).isNull());
}

TEST_F(GuiTest, InstallStandardToolsIsIdempotent)
{
    const int sources = static_cast<int>(server.eventSources().size());
    installStandardTools(server);
    EXPECT_EQ(server.eventSources().size(), sources);
    EXPECT_TRUE(server.instructions().contains(QStringLiteral("window_list")));
    EXPECT_EQ(server.instructions().count(QStringLiteral("Use window_list")), 1);
}

TEST(GuiStandalone, LogSourceAlreadyTaken)
{
    const LogEventSource taken; // occupies the process-wide message handler
    Server s;
    installStandardTools(s);
    for (EventSource *source : s.eventSources())
        EXPECT_EQ(qobject_cast<LogEventSource *>(source), nullptr) << source->name().toStdString();
}

TEST(GuiStandalone, NoVisibleWindows)
{
    installWidgetsIntegration();
    const auto windows = QGuiApplication::topLevelWindows();
    bool anyVisible = false;
    for (const QWindow *w : windows)
        anyVisible |= w->isVisible();
    if (anyVisible)
        GTEST_SKIP() << "other windows are visible";
    const auto none = Gui::findWindow(QString());
    ASSERT_FALSE(none);
    EXPECT_TRUE(none.error().message.contains(QStringLiteral("no visible windows")));
}

TEST(GuiStandalone, OnlyPopupWindowVisible)
{
    QWidget popup(nullptr, Qt::ToolTip);
    popup.resize(50, 20);
    popup.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&popup));
    if (QGuiApplication::focusWindow() || QGuiApplication::modalWindow())
        GTEST_SKIP() << "a focus or modal window exists";
    EXPECT_EQ(Gui::findWindow(QString()), popup.windowHandle());
}

TEST(GuiStandalone, NonNativeDialogsOnRequest)
{
    const bool before = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    qputenv("SONDE_NON_NATIVE_DIALOGS", "1");
    {
        Server s;
        installStandardTools(s);
        EXPECT_TRUE(QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs));
        const auto sources = s.eventSources();
        EXPECT_EQ(std::count_if(sources.cbegin(), sources.cend(),
                                [](const EventSource *e) {
                                    return e->name() == QLatin1StringView("stalls");
                                }),
                  1);
    }
    qunsetenv("SONDE_NON_NATIVE_DIALOGS");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, before);
}

TEST_F(GuiTest, WindowResizeResizesWidgetsAndQuickWindows)
{
    // A widget window goes through the widget, so its layout follows.
    QString t = text(QStringLiteral("window_resize"),
                     { { QStringLiteral("window"), QStringLiteral("Form Window") },
                       { QStringLiteral("width"), 400 },
                       { QStringLiteral("height"), 500 } });
    EXPECT_TRUE(t.contains(QStringLiteral("320x480 -> 400x500"))) << t.toStdString();
    EXPECT_EQ(form->size(), QSize(400, 500));
    EXPECT_EQ(edit->width(),
              form->contentsRect().width() - form->layout()->contentsMargins().left()
                      - form->layout()->contentsMargins().right());

    // Only the width given: the height stays.
    t = text(QStringLiteral("window_resize"),
             { { QStringLiteral("window"), QStringLiteral("quickWin") },
               { QStringLiteral("width"), 250 } });
    EXPECT_TRUE(t.contains(QStringLiteral("300x200 -> 250x200"))) << t.toStdString();
    EXPECT_EQ(quick->size(), QSize(250, 200));
    EXPECT_EQ(quick->contentItem()->width(), 250);
    // QWindow has no "size" property: resizing it mustn't add a dynamic one.
    EXPECT_FALSE(quick->dynamicPropertyNames().contains("size"));
}

TEST_F(GuiTest, WindowResizeSaysWhyItGotAnotherSize)
{
    form->setMinimumSize(300, 300);
    const QString t = text(QStringLiteral("window_resize"),
                           { { QStringLiteral("window"), QStringLiteral("Form Window") },
                             { QStringLiteral("width"), 100 },
                             { QStringLiteral("height"), 100 },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(
            t.contains(QStringLiteral("asked for 100x100: smaller than its minimum size 300x300")))
            << t.toStdString();

    EXPECT_TRUE(fails(QStringLiteral("window_resize"),
                      { { QStringLiteral("window"), QStringLiteral("Form Window") } }));
    EXPECT_TRUE(fails(QStringLiteral("window_resize"),
                      { { QStringLiteral("window"), QStringLiteral("Form Window") },
                        { QStringLiteral("width"), 0 } }));
    EXPECT_TRUE(fails(QStringLiteral("window_resize"),
                      { { QStringLiteral("window"), QStringLiteral("no such window") },
                        { QStringLiteral("width"), 100 } }));
}
