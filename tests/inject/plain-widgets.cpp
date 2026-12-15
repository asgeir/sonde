// A Qt Widgets application that doesn't embed Sonde, for tests/inject_test.py (design
// 0117): a button that counts its clicks, and what the environment says after Qt started.

#include <QtCore/QVariant>
#include <QtWidgets/QApplication>
#include <QtWidgets/QPushButton>

int main(int argc, char **argv)
{
    const QApplication app(argc, argv);
    QPushButton button(QStringLiteral("Count"));
    button.setObjectName(QStringLiteral("counter"));
    // The environment after Qt started, as the application's children would inherit it.
    for (const char *name : { "LD_PRELOAD", "DYLD_INSERT_LIBRARIES", "SONDE_HTTP", "SONDE_LOCAL" })
        button.setProperty(name, QString::fromLocal8Bit(qgetenv(name)));
    button.setProperty("clicks", 0);
    QObject::connect(&button, &QPushButton::clicked, &button, [&button] {
        button.setProperty("clicks", button.property("clicks").toInt() + 1);
    });
    button.show();
    return QApplication::exec();
}
