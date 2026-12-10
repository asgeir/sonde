/// @file main.cpp
/// @brief sonde-viewer, which `sonde view` runs: relays an MCP client to the application as
///        `sonde bridge` does, and opens the windows the agent asks for, over mirrors of the
///        application's objects (design 0071).

#include "viewer.h"

#include "arguments.h"
#include "bridgecommand.h"
#include "commands.h"
#include "common.h"

#include <QtGui/QGuiApplication>

#include <cstdio>

using namespace Sonde::Cli;

/// @brief The entry point: starts the viewer's own server, then relays until the client or
///        the application is done.
int main(int argc, char **argv)
{
    const QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("sonde-viewer"));
    // The agent's windows come and go; the viewer stays while its client is there.
    QGuiApplication::setQuitOnLastWindowClosed(false);
    try {
        QStringList args = QCoreApplication::arguments().mid(1);
        const Options options = takeOptions(args);
        if (args.contains(QStringLiteral("--help")) || args.contains(QStringLiteral("-h"))) {
            print(QStringLiteral(
                    "usage: sonde view [--docker CONTAINER [SOCKET] [--user USER] [--timeout "
                    "SECONDS]] [--hold SECONDS] [--answer-after SECONDS] [--profile PROFILE]\n"
                    "Relays an MCP client to this checkout's application, as `sonde bridge` "
                    "does, and adds the window tools (ui_open and the rest) an application "
                    "without windows lacks: their windows open here, over the application's "
                    "objects."));
            return 0;
        }
        Sonde::Viewer::ViewerExtension viewer;
        // The bridge narrows the agent's tools to --profile; the viewer, its windows' writes.
        viewer.setProfileLimit(parseArguments(command(QStringLiteral("view"))->spec, args)
                                       .values.value(QStringLiteral("--profile")));
        QString error;
        if (!viewer.start(&error))
            fail(error, 1);
        bridgeCommand(options, args, &viewer); // doesn't return
    } catch (const Exit &exit) {
        if (!exit.message.isEmpty())
            printError(QStringLiteral("sonde-viewer: ") + exit.message);
        static_cast<void>(std::fflush(stdout));
        return exit.status;
    }
}
