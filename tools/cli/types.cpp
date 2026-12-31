/// @file types.cpp
/// @brief `sonde types`: TypeScript declarations for repro scripts (design 0035).

#include "types.h"

#include "arguments.h"
#include "commands.h"
#include "common.h"

#include <QtCore/QJsonObject>

namespace Sonde::Cli {

namespace {

/// @brief The helpers every script has, as declarations.
constexpr QLatin1StringView kHelpers{ R"TS(
/** What a tool returns: its structured result, its text, and the files its images were saved to. */
interface SondeResult {
    /** What the tool says beyond its data: a hint, a note or a summary (design 0040). */
    $message?: string;
    /** The text the tool answered with: for a tool with structured data, that data as JSON. */
    text: string;
    /** The files its images were saved to (sonde-N.png, in .sonde/state/images/ in a project). */
    images: string[];
    /** For a tool that checks or waits: whether the condition was met. */
    met?: boolean;
    [key: string]: unknown;
}

/** A tool refused, or the application couldn't be reached. Uncaught, it ends the script with exit status 1. */
declare class ToolError extends Error {
    /** The tool's result, if it answered. */
    result?: SondeResult;
}

/**
 * Fails the script, with exit status 4, if `value` is a result whose `met` is false, or is
 * otherwise false. Returns `value`.
 */
declare function check<T>(value: T, message?: string): T;

/** Prints a line on standard error; values that aren't strings as JSON. */
declare function log(...values: unknown[]): void;

/** Waits `ms` milliseconds. Prefer state_wait and event_wait, which wait only as long as needed. */
declare function sleep(ms: number): void;

/** The script's own arguments: what follows its file name in `sonde run SCRIPT ARG...`. */
declare const args: string[];

/** Builds and starts the application, as `sonde start` does, and waits until it is ready. A failed build ends the script with exit status 2. The application is stopped when the script ends. `args` go to the application after "run"'s, as `sonde start -- ARGS` gives them; `build: false` starts it without building, as `--no-build` does. */
declare function start(options?: { args?: string[]; build?: boolean }): void;

/** The same as start(). */
declare function restart(options?: { args?: string[]; build?: boolean }): void;

/** Stops the application, as `sonde stop` does. */
declare function stop(): void;
)TS" };

/// @brief @p text made safe inside a `/** */` comment.
QString comment(const QString &text, const QString &indent)
{
    QString safe = text.trimmed();
    safe.replace(QStringLiteral("*/"), QStringLiteral("*\\/"));
    if (!safe.contains(u'\n'))
        return QStringLiteral("%1/** %2 */\n").arg(indent, safe);
    QString out = indent + QStringLiteral("/**\n");
    for (const QString &line : safe.split(u'\n'))
        out += QStringLiteral("%1 *%2\n").arg(indent, line.isEmpty() ? QString() : u' ' + line);
    return out + indent + QStringLiteral(" */\n");
}

/// @brief The TypeScript type of JSON schema @p schema.
QString typeOf(const QJsonObject &schema)
{
    const QJsonArray choices = schema.value(QStringLiteral("enum")).toArray();
    if (!choices.isEmpty()) {
        QStringList literals;
        for (const auto &c : choices) {
            literals << (c.isString() ? QStringLiteral("\"%1\"").arg(c.toString())
                                      : QString::number(c.toDouble()));
        }
        return literals.join(QStringLiteral(" | "));
    }
    // One of several types, as object_invoke's args (design 0164).
    if (const QJsonArray types = schema.value(QStringLiteral("type")).toArray(); !types.isEmpty()) {
        QStringList each;
        for (const auto &t : types) {
            QJsonObject one = schema;
            one.insert(QStringLiteral("type"), t);
            each << typeOf(one);
        }
        return each.join(QStringLiteral(" | "));
    }
    const QString type = schema.value(QStringLiteral("type")).toString();
    if (type == QLatin1StringView("string"))
        return QStringLiteral("string");
    if (type == QLatin1StringView("integer") || type == QLatin1StringView("number"))
        return QStringLiteral("number");
    if (type == QLatin1StringView("boolean"))
        return QStringLiteral("boolean");
    if (type == QLatin1StringView("array")) {
        const QString item = typeOf(schema.value(QStringLiteral("items")).toObject());
        return item.contains(u' ') ? QStringLiteral("(%1)[]").arg(item)
                                   : item + QStringLiteral("[]");
    }
    if (type == QLatin1StringView("object"))
        return QStringLiteral("{ [key: string]: unknown }");
    return QStringLiteral("unknown");
}

/// @brief @p name (input_click) as a type name (InputClickArgs).
QString argsTypeName(const QString &name)
{
    QString out;
    for (const QString &part : name.split(u'_', Qt::SkipEmptyParts))
        out += part.at(0).toUpper() + part.mid(1);
    return out + QStringLiteral("Args");
}

/// @brief The declarations of tool @p tool: its arguments' interface and its function.
QString toolDeclaration(const QJsonObject &tool)
{
    const QString name = tool.value(QStringLiteral("name")).toString();
    const QJsonObject schema = tool.value(QStringLiteral("inputSchema")).toObject();
    const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
    QStringList required;
    for (const auto &r : schema.value(QStringLiteral("required")).toArray())
        required << r.toString();

    const QString typeName = argsTypeName(name);
    QString out = QStringLiteral("\ninterface %1 {\n").arg(typeName);
    for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
        const QJsonObject property = it.value().toObject();
        const QString description = property.value(QStringLiteral("description")).toString();
        if (!description.isEmpty())
            out += comment(description, QStringLiteral("    "));
        out += QStringLiteral("    %1%2: %3;\n")
                       .arg(it.key(), required.contains(it.key()) ? QString() : QStringLiteral("?"),
                            typeOf(property));
    }
    out += QStringLiteral("}\n");
    out += comment(tool.value(QStringLiteral("description")).toString(), QString());
    out += QStringLiteral("declare function %1(args%2: %3): SondeResult;\n")
                   .arg(name, required.isEmpty() ? QStringLiteral("?") : QString(), typeName);
    return out;
}

} // namespace

QString scriptDeclarations(const QJsonArray &tools)
{
    QString out = QStringLiteral(
            "// Declarations for `sonde run` scripts (design 0035), written by `sonde types` from "
            "the\n// application's tools. Keep this file next to the scripts, with a "
            "jsconfig.json, and an\n// editor with a TypeScript service completes and checks "
            "them (add // @ts-check at the top).\n");
    out += kHelpers;
    for (const auto &tool : tools)
        out += toolDeclaration(tool.toObject());
    return out;
}

void typesCommand(const Options &options, const QStringList &args)
{
    // The options may come after the command too (designs 0067, 0167).
    Options merged = options;
    QStringList words = args;
    takeOptionsAnywhere(words, merged);
    parseArguments(command(QStringLiteral("types"))->spec, words);
    Client client = clientFrom(merged);
    const QJsonObject result = client.request(QStringLiteral("tools/list"), { });
    write(scriptDeclarations(result.value(QStringLiteral("tools")).toArray()));
#ifndef SONDE_SCRIPTING
    printError(QStringLiteral("sonde types: ") + QString::fromLatin1(kNoScripting));
#endif
}

} // namespace Sonde::Cli
