// GoogleTest entry point for the GUI tests: a QApplication on the offscreen
// platform (unless QT_QPA_PLATFORM says otherwise).

#include <QtWidgets/QApplication>

#include "handover_p.h"
#include "testsupport.h"

#include <gtest/gtest.h>

int main(int argc, char **argv)
{
    SondeTest::reportCrashesOnStderr();
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    const QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("sonde-gui-tests"));
    // Tests press the hand-over panel's buttons right after it changes; the one that tests
    // the guard sets it itself (design 0084).
    Sonde::HandoverState::setPressGuard(std::chrono::milliseconds::zero());
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
