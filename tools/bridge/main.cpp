/// @file main.cpp
/// @brief sonde-bridge: exposes a Sonde local-socket server as a stdio MCP server.

// sonde-bridge [--wait | --wait-timeout SECONDS] [--reconnect [--hold SECONDS]] <local server name or path>
//
// The bridge itself is in bridge.cpp, which `sonde bridge` runs too (design 0030).

#include "bridge.h"

#include <QtCore/QCommandLineParser>
#include <QtCore/QHash>
#include <QtCore/QCoreApplication>

#include <cstdio>
#include <cstdlib>

using namespace Sonde::Bridge;

/// @brief Connects to the local server and copies lines between it and stdin/stdout.
int main(int argc, char **argv)
{
    const QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("sonde-bridge"));

    // The options are described once, in the bridge's library, so that sonde's man page for
    // sonde-bridge says the same (design 0036).
    QCommandLineParser parser;
    parser.setApplicationDescription(commandLineDescription());
    parser.addHelpOption();
    QHash<QString, QCommandLineOption> options;
    for (const OptionDoc &o : commandLineOptions()) {
        const QCommandLineOption option(o.name, o.description, o.valueName);
        parser.addOption(option);
        options.insert(o.name, option);
    }
    const QCommandLineOption waitOption = *options.constFind(QStringLiteral("wait"));
    const QCommandLineOption waitTimeoutOption = *options.constFind(QStringLiteral("wait-timeout"));
    const QCommandLineOption reconnectOption = *options.constFind(QStringLiteral("reconnect"));
    const QCommandLineOption holdOption = *options.constFind(QStringLiteral("hold"));
    const QCommandLineOption answerAfterOption = *options.constFind(QStringLiteral("answer-after"));
    const QCommandLineOption profileOption = *options.constFind(QStringLiteral("profile"));
    const auto [argument, argumentHelp] = commandLineArgument();
    parser.addPositionalArgument(argument, argumentHelp);
    parser.process(app);
    if (parser.positionalArguments().size() != 1)
        parser.showHelp(2);

    RetryPolicy policy;
    policy.retry = parser.isSet(waitOption);
    if (parser.isSet(waitTimeoutOption)) {
        bool ok = false;
        policy.seconds = parser.value(waitTimeoutOption).toInt(&ok);
        if (!ok || policy.seconds < 0) {
            (void)std::fprintf(stderr, "sonde-bridge: --wait-timeout needs a number of seconds\n");
            return 2;
        }
        policy.retry = policy.seconds > 0; // 0 seconds: a single attempt
    }
    policy.reconnect = parser.isSet(reconnectOption);
    if (parser.isSet(holdOption)) {
        const std::optional<int> hold = holdSeconds(parser.value(holdOption));
        if (!hold) {
            (void)std::fprintf(stderr,
                               "sonde-bridge: --hold needs a number of seconds (0 to 3600)\n");
            return 2;
        }
        policy.holdSeconds = *hold;
        policy.holdGiven = true;
    }
    if (parser.isSet(answerAfterOption)) {
        const std::optional<int> after = holdSeconds(parser.value(answerAfterOption));
        if (!after) {
            (void)std::fprintf(
                    stderr, "sonde-bridge: --answer-after needs a number of seconds (0 to 3600)\n");
            return 2;
        }
        policy.answerAfterSeconds = *after;
    }
    if (parser.isSet(profileOption)) {
        policy.profile = parser.value(profileOption);
        if (!isProfileName(policy.profile)) {
            (void)std::fprintf(stderr, "sonde-bridge: --profile is monitor, observe or full\n");
            return 2;
        }
    }
    if (policy.reconnect && !parser.isSet(waitTimeoutOption))
        policy.retry = true;

    // _Exit: the thread reading stdin may still be blocked.
    std::_Exit(run(parser.positionalArguments().constFirst(), policy));
}
