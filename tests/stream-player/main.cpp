// GoogleTest entry point for the stream-player example's tests: its frames are QImages, and
// the overlay stage draws text, so a QGuiApplication must exist: on the offscreen platform
// (unless QT_QPA_PLATFORM says otherwise), as test discovery runs it with no display.

#include <QtGui/QGuiApplication>

#include "testsupport.h"

#include <gtest/gtest.h>

int main(int argc, char **argv)
{
    SondeTest::reportCrashesOnStderr();
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    const QGuiApplication app(argc, argv);
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
