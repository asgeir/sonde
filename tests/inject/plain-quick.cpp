// A Qt Quick application that doesn't embed Sonde, for tests/inject_test.py (design 0117):
// its engine is created in main(), before exec(), as most are.

#include <QtGui/QGuiApplication>
#include <QtQml/QQmlApplicationEngine>

int main(int argc, char **argv)
{
    const QGuiApplication app(argc, argv);
    QQmlApplicationEngine engine;
    engine.loadData(R"(
        import QtQuick
        Window {
            objectName: "main"
            visible: true
            width: 200; height: 100
            property int base: 2
            property int doubled: base * 2
            Text { objectName: "label"; text: "doubled " + parent.doubled }
        })");
    return engine.rootObjects().isEmpty() ? 1 : QGuiApplication::exec();
}
