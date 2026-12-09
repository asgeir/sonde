// Signal traces in QML (design 0086): what a QML handler emits, and in which order.

#include "guifixture.h"

#include <QtQml/QQmlComponent>
#include <QtQuick/QQuickItem>

using namespace Sonde;
using namespace SondeTest;

TEST_F(GuiTest, AQmlHandlerRunsBeforeItsSignalBegins)
{
    // Qt calls a QML handler (onFired) before it tells Sonde that the signal began, so what
    // the handler emits is listed first, and not inside the signal (design 0086's
    // implementation notes). A slot connected in C++ is nested (tests/core/test_signals.cpp).
    // If a Qt changes that order, this test says so, and the guide can say less.
    QQmlComponent component(&engine);
    component.setData("import QtQuick\n"
                      "Item {\n"
                      "    objectName: 'traced'\n"
                      "    signal fired()\n"
                      "    property int value: 0\n"
                      "    onFired: value = 2\n"
                      "}",
                      QUrl());
    const std::unique_ptr<QObject> item(component.create());
    ASSERT_TRUE(item) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(item.get())->setParentItem(quick->contentItem());
    const QJsonObject t = call(QStringLiteral("signal_trace_start"),
                               { { QStringLiteral("object"), QStringLiteral("traced") } })
                                  .value(QStringLiteral("structuredContent"))
                                  .toObject();
    QMetaObject::invokeMethod(item.get(), "fired");
    const QString s =
            resultText(call(QStringLiteral("signal_trace_stop"),
                            { { QStringLiteral("trace"), t.value(QStringLiteral("trace")) } }));
    if (!s.contains(QStringLiteral("In the order they began")))
        GTEST_SKIP() << "this Qt's signal-spy callbacks aren't available";
    const qsizetype changed = s.indexOf(QStringLiteral("  #1 "));
    EXPECT_GE(changed, 0) << s.toStdString();
    EXPECT_TRUE(s.mid(changed).startsWith(QStringLiteral("  #1 "))
                && s.indexOf(QStringLiteral("valueChanged()"))
                        < s.indexOf(QStringLiteral("fired()")))
            << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("\n  #2 "))) << s.toStdString(); // not indented under #1
}
