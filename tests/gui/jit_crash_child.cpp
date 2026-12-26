/// @file jit_crash_child.cpp
/// @brief A program that listens on the local socket named by its argument, then crashes in C++
///        that JavaScript called, for the crash record's test (design 0147). Run it with
///        QV4_JIT_CALL_THRESHOLD=0, so that Qt compiles the JavaScript first.

#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QObject>
#include <QtCore/QTimer>
#include <QtQml/QJSEngine>

namespace {

/// @brief What the JavaScript calls.
class Crasher : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    /// @brief Faults.
    Q_INVOKABLE void crash()
    {
        // The pointer is volatile too: a compiler that knows it is null may leave the call out.
        volatile int *volatile nothing = nullptr;
        *nothing = 1; // NOLINT(clang-analyzer-core.NullDereference): the point of the program
    }
};

} // namespace

/// @brief Listens, lets the event loop turn, then crashes.
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    Sonde::Server server;
    if (!server.listenLocal(QCoreApplication::arguments().value(1)))
        return 3;
    QJSEngine engine;
    engine.globalObject().setProperty(QStringLiteral("crasher"),
                                      engine.newQObject(new Crasher(&engine)));
    // After the turn on which the crash record's handler is installed.
    QTimer::singleShot(50, &app, [&engine] {
        engine.evaluate(QStringLiteral("function inner() { crasher.crash(); return 1; }\n"
                                       "function outer() { return inner() + 1; }\n"
                                       "outer() + 1;"));
    });
    return QCoreApplication::exec();
}

#include "jit_crash_child.moc"
