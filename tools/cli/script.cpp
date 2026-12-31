/// @file script.cpp
/// @brief `sonde run`: repro scripts in JavaScript, run in QuickJS (design 0035).
///
/// The script's globals are made by a prelude, in JavaScript, over a few native functions in
/// `__sonde`. A name with an underscore that the script doesn't define is a tool: the global
/// object's prototype is a Proxy that makes a function for it, so no tool list is needed
/// before the script runs (it may start the application first). A failed check, or a start
/// that fails, ends the script with an uncatchable error, and the status is kept here.
///
/// No C++ exception may cross QuickJS's C frames: every native function catches them.

#include "script.h"

#include "arguments.h"
#include "commands.h"
#include "common.h"
#include "project.h"
#include "run.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QThread>

#include <quickjs.h>

#include <optional>

namespace Sonde::Cli {

namespace {

/// @brief The exit status `git bisect run` takes as "can't test this commit".
constexpr int kBisectSkip = 125;

/// @brief The prelude (see scriptPrelude()).
constexpr const char *kPrelude = R"JS(
"use strict";
(() => {
    const native = globalThis.__sonde;
    delete globalThis.__sonde;

    class ToolError extends Error {
        constructor(message, result) {
            super(message);
            this.name = "ToolError";
            this.result = result;
        }
    }

    const show = (value) => typeof value === "string" ? value : JSON.stringify(value);

    // start() and restart(): nothing, or { args, build } (design 0175). A mistake ends the
    // script as a usage error does.
    const startWith = (name, options) => {
        const wrong = (why) => native.start(true, "[]", `${name}() ${why}`);
        if (options === undefined)
            return native.start(true, "[]", "");
        if (options === null || typeof options !== "object" || Array.isArray(options))
            return wrong("takes { args, build }, or nothing");
        for (const key of Object.keys(options)) {
            if (key !== "args" && key !== "build")
                return wrong(`takes args and build, not '${key}'`);
        }
        const args = options.args === undefined ? [] : options.args;
        if (!Array.isArray(args) || !args.every((a) => typeof a === "string"))
            return wrong("takes args as an array of strings");
        if (options.build !== undefined && typeof options.build !== "boolean")
            return wrong("takes build as true or false");
        return native.start(options.build !== false, JSON.stringify(args), "");
    };

    const globals = {
        ToolError,
        check(value, message) {
            const isResult = value !== null && typeof value === "object";
            const ok = isResult ? value.met !== false : Boolean(value);
            if (!ok) {
                // What the tool said, for a person: its message (design 0040), else its text.
                const detail = !isResult ? ""
                        : typeof value.$message === "string" ? value.$message
                        : typeof value.text === "string" ? value.text : "";
                native.fail(message === undefined ? (detail || "check failed")
                                                  : detail ? `${message}: ${detail}` : String(message));
            }
            return value;
        },
        log(...values) { native.log(values.map(show).join(" ")); },
        sleep(ms) { native.sleep(Number(ms) || 0); },
        start(options) { startWith("start", options); },
        restart(options) { startWith("restart", options); },
        stop() { native.stop(); },
    };
    for (const [name, value] of Object.entries(globals)) {
        Object.defineProperty(globalThis, name, { value, writable: false, enumerable: false });
    }

    // A tool's name has an underscore; a script's own names may have one too, and win.
    const toolName = /^[a-z][a-z0-9]*(_[a-z0-9]+)+$/;
    const tools = new Map();
    const tool = (name) => {
        if (!tools.has(name)) {
            tools.set(name, function (args = {}) {
                const answer = native.call(name, args);
                if (answer.error !== undefined)
                    throw new ToolError(answer.error, answer.result);
                return answer.result;
            });
        }
        return tools.get(name);
    };
    const isTool = (target, key) =>
        typeof key === "string" && toolName.test(key) && !Reflect.has(target, key);
    Object.setPrototypeOf(globalThis, new Proxy(Object.getPrototypeOf(globalThis), {
        has(target, key) { return isTool(target, key) || Reflect.has(target, key); },
        get(target, key, receiver) {
            return isTool(target, key) ? tool(key) : Reflect.get(target, key, receiver);
        },
    }));
})();
)JS";

/// @brief Runs one script: its engine, its client, and what ends it.
class Runner
{
public:
    /// @brief A runner that finds the application as @p options say.
    explicit Runner(Options options) : m_options(std::move(options)) { }

    Runner(const Runner &) = delete;
    Runner &operator=(const Runner &) = delete;
    Runner(Runner &&) = delete;
    Runner &operator=(Runner &&) = delete;

    /// @brief Frees the engine.
    ~Runner()
    {
        if (m_ctx)
            JS_FreeContext(m_ctx);
        if (m_rt)
            JS_FreeRuntime(m_rt);
    }

    /// @brief Runs @p source, named @p fileName, with @p scriptArgs as `args`.
    /// @return The exit status (before any --bisect mapping).
    int run(const QByteArray &source, const QString &fileName, const QStringList &scriptArgs)
    {
        m_fileName = fileName;
        m_rt = JS_NewRuntime();
        m_ctx = JS_NewContext(m_rt);
        JS_SetContextOpaque(m_ctx, this);
        installNatives(scriptArgs);

        const JSValue prelude =
                JS_Eval(m_ctx, kPrelude, std::strlen(kPrelude), "<sonde>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(prelude)) {
            reportException(QStringLiteral("<sonde>"));
            return 1;
        }
        JS_FreeValue(m_ctx, prelude);

        const QByteArray name = fileName.toUtf8();
        const JSValue value = JS_Eval(m_ctx, source.constData(), static_cast<size_t>(source.size()),
                                      name.constData(), JS_EVAL_TYPE_GLOBAL);
        int status = 0;
        if (JS_IsException(value)) {
            status = finished(fileName);
        } else {
            JS_FreeValue(m_ctx, value);
            status = runJobs(fileName);
        }
        letGo();
        if (m_started) {
            try {
                stop(findProject(m_options.config, m_options.app), true);
            } catch (const Exit &e) {
                // Stopping is tidying up; the script's own status stands.
                if (!e.message.isEmpty())
                    printError(e.message);
            }
        }
        return status;
    }

private:
    /// @brief Lets go of the keys the script held down and didn't release, so that none stays
    ///        down in the application after it (design 0163). Quietly: it is tidying up.
    void letGo()
    {
        for (const QJsonObject &where : std::as_const(m_heldIn)) {
            QJsonObject args = where;
            args.insert(QStringLiteral("release"), true);
            try {
                client().request(QStringLiteral("tools/call"),
                                 { { QStringLiteral("name"), QStringLiteral("input_keys") },
                                   { QStringLiteral("arguments"), args } });
            } catch (const Exit &) { // NOLINT(bugprone-empty-catch): gone with the application
            } catch (const std::exception &) { // NOLINT(bugprone-empty-catch): likewise
            }
        }
        m_heldIn.clear();
        // And unplugs the gamepads it plugged in (design 0176), which lets go of what they hold.
        for (const QJsonObject &where : std::as_const(m_padsIn)) {
            QJsonObject args = where;
            args.insert(QStringLiteral("connect"), false);
            try {
                client().request(QStringLiteral("tools/call"),
                                 { { QStringLiteral("name"), QStringLiteral("input_gamepad") },
                                   { QStringLiteral("arguments"), args } });
            } catch (const Exit &) { // NOLINT(bugprone-empty-catch): gone with the application
            } catch (const std::exception &) { // NOLINT(bugprone-empty-catch): likewise
            }
        }
        m_padsIn.clear();
        // And lets go of the mouse buttons input_click held (design 0185).
        for (const QJsonObject &where : std::as_const(m_buttonsIn)) {
            QJsonObject args = where;
            args.insert(QStringLiteral("release"), true);
            try {
                client().request(QStringLiteral("tools/call"),
                                 { { QStringLiteral("name"), QStringLiteral("input_click") },
                                   { QStringLiteral("arguments"), args } });
            } catch (const Exit &) { // NOLINT(bugprone-empty-catch): gone with the application
            } catch (const std::exception &) { // NOLINT(bugprone-empty-catch): likewise
            }
        }
        m_buttonsIn.clear();
    }

    /// @brief Notes from an input_gamepad call with @p args, which answered @p text, whether it
    ///        plugged a gamepad in or unplugged one, for letGo().
    void notePad(const QJsonObject &args, const QString &text)
    {
        QJsonObject where;
        if (args.contains(QStringLiteral("window")))
            where.insert(QStringLiteral("window"), args.value(QStringLiteral("window")));
        where.insert(QStringLiteral("gamepad"), args.value(QStringLiteral("gamepad")).toInt(0));
        if (text.startsWith(QLatin1String("Disconnected gamepad"))) {
            m_padsIn.removeAll(where);
        } else if ((text.startsWith(QLatin1String("Connected gamepad"))
                    || text.contains(QLatin1String(", connecting it first in surface")))
                   && !m_padsIn.contains(where)) {
            m_padsIn.append(where);
        }
    }

    /// @brief The Runner of @p ctx.
    static Runner *of(JSContext *ctx) { return static_cast<Runner *>(JS_GetContextOpaque(ctx)); }

    /// @brief Adds `__sonde` and `args` to the global object.
    void installNatives(const QStringList &scriptArgs)
    {
        const JSValue global = JS_GetGlobalObject(m_ctx);
        JSValue native = JS_NewObject(m_ctx);
        const auto add = [this, &native](const char *name, JSCFunction *function, int length) {
            JS_SetPropertyStr(m_ctx, native, name, JS_NewCFunction(m_ctx, function, name, length));
        };
        add("call", &Runner::nativeCall, 2);
        add("fail", &Runner::nativeFail, 1);
        add("log", &Runner::nativeLog, 1);
        add("sleep", &Runner::nativeSleep, 1);
        add("start", &Runner::nativeStart, 3);
        add("stop", &Runner::nativeStop, 0);
        JS_SetPropertyStr(m_ctx, global, "__sonde", native);

        const JSValue list = JS_NewArray(m_ctx);
        for (qsizetype i = 0; i < scriptArgs.size(); ++i) {
            const QByteArray arg = scriptArgs.at(i).toUtf8();
            JS_SetPropertyUint32(
                    m_ctx, list, static_cast<uint32_t>(i),
                    JS_NewStringLen(m_ctx, arg.constData(), static_cast<size_t>(arg.size())));
        }
        JS_SetPropertyStr(m_ctx, global, "args", list);
        JS_FreeValue(m_ctx, global);
    }

    /// @brief Runs the jobs promises queued, if the script used any.
    /// @return The exit status.
    int runJobs(const QString &fileName)
    {
        JSContext *jobContext = nullptr;
        while (true) {
            const int ran = JS_ExecutePendingJob(m_rt, &jobContext);
            if (ran == 0)
                return 0;
            if (ran < 0)
                return finished(fileName);
        }
    }

    /// @brief The script threw: says why, unless it ended itself (a failed check or start).
    /// @return The exit status.
    int finished(const QString &fileName)
    {
        if (m_endStatus) {
            const JSValue exception = JS_GetException(m_ctx);
            JS_FreeValue(m_ctx, exception);
            if (!m_endMessage.isEmpty())
                printError(m_endMessage);
            return *m_endStatus;
        }
        reportException(fileName);
        return 1;
    }

    /// @brief Prints the pending exception, with its stack, as thrown in @p fileName.
    void reportException(const QString &fileName)
    {
        const JSValue exception = JS_GetException(m_ctx);
        QString text = string(exception);
        if (JS_IsError(exception)) {
            for (const QString &frame : scriptFrames(exception))
                text += QStringLiteral("\n    ") + frame;
        }
        JS_FreeValue(m_ctx, exception);
        printError(QStringLiteral("sonde run: %1: %2").arg(fileName, text));
    }

    /// @brief The frames of error @p error's stack in the script ("at f (repro.js:3:5)"),
    ///        without the prelude's or native functions'.
    QStringList scriptFrames(JSValueConst error) const
    {
        QStringList frames;
        const JSValue stack = JS_GetPropertyStr(m_ctx, error, "stack");
        if (JS_IsString(stack)) {
            for (const QString &line : string(stack).split(u'\n', Qt::SkipEmptyParts)) {
                const QString frame = line.trimmed();
                if (!frame.isEmpty() && !frame.contains(QLatin1StringView("<sonde>"))
                    && !frame.contains(QLatin1StringView("(native)")))
                    frames << frame;
            }
        }
        JS_FreeValue(m_ctx, stack);
        return frames;
    }

    /// @brief @p value as a string, as String() makes it.
    QString string(JSValueConst value) const
    {
        size_t length = 0;
        const char *chars = JS_ToCStringLen(m_ctx, &length, value);
        if (!chars)
            return { };
        QString out = QString::fromUtf8(chars, static_cast<qsizetype>(length));
        JS_FreeCString(m_ctx, chars);
        return out;
    }

    /// @brief Ends the script with @p status, printing @p message: an error no `catch` stops.
    JSValue end(int status, const QString &message)
    {
        const JSValue error = JS_NewError(m_ctx);
        // Where in the script it ended: the first frame that isn't the prelude's.
        const QStringList frames = scriptFrames(error);
        m_endStatus = status;
        m_endMessage = frames.isEmpty() ? message
                                        : QStringLiteral("%1\n    %2").arg(message, frames.first());
        const QByteArray text = message.toUtf8();
        JS_SetPropertyStr(
                m_ctx, error, "message",
                JS_NewStringLen(m_ctx, text.constData(), static_cast<size_t>(text.size())));
        JS_SetUncatchableError(m_ctx, error);
        return JS_Throw(m_ctx, error);
    }

    /// @brief @p json parsed into a JavaScript value.
    JSValue fromJson(const QJsonObject &json) const
    {
        const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
        return JS_ParseJSON(m_ctx, text.constData(), static_cast<size_t>(text.size()), "<result>");
    }

    /// @brief The client, made when the first tool is called (after any start()).
    Client &client()
    {
        // A Client can't be moved: made in place, from clientFrom()'s result.
        struct FromOptions
        {
            const Options &options; ///< The options the client is made from.
            // Implicit: emplace() makes the Client from it.
            // NOLINTNEXTLINE(*-explicit-constructor)
            operator Client() const { return clientFrom(options); }
        };
        if (!m_client)
            m_client.emplace(FromOptions{ m_options });
        return *m_client;
    }

    /// @brief `__sonde.call(name, args)`: calls a tool. Returns `{result}`, or `{error, result}`
    ///        if it refused or couldn't be reached.
    static JSValue nativeCall(JSContext *ctx, JSValueConst /*thisValue*/, int argc,
                              JSValueConst *argv)
    {
        Runner *self = of(ctx);
        if (argc < 2)
            return JS_ThrowTypeError(ctx, "call(name, args)");
        const QString name = self->string(argv[0]);
        JSValue argsJson = JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED);
        if (JS_IsException(argsJson))
            return argsJson;
        const QJsonDocument args = QJsonDocument::fromJson(self->string(argsJson).toUtf8());
        JS_FreeValue(ctx, argsJson);
        if (!args.isObject()) {
            return JS_ThrowTypeError(
                    ctx, "%s: the arguments must be an object, such as { object: \"#name\" }",
                    name.toUtf8().constData());
        }
        if (name == QLatin1StringView("input_keys")
            && args.object().value(QStringLiteral("hold")).toBool()) {
            // Where it holds keys, a window or surface, for letGo().
            QJsonObject where;
            if (args.object().contains(QStringLiteral("window"))) {
                where.insert(QStringLiteral("window"),
                             args.object().value(QStringLiteral("window")));
            }
            if (!self->m_heldIn.contains(where))
                self->m_heldIn.append(where);
        }
        if (name == QLatin1StringView("input_click")
            && args.object().value(QStringLiteral("hold")).toBool()) {
            // The button it holds, and where, for letGo(); a release of one with nothing held
            // answers at once.
            QJsonObject where;
            for (const QString &key : { QStringLiteral("window"), QStringLiteral("button") }) {
                if (args.object().contains(key))
                    where.insert(key, args.object().value(key));
            }
            if (!self->m_buttonsIn.contains(where))
                self->m_buttonsIn.append(where);
        }
        QJsonObject answer;
        try {
            const QJsonObject result =
                    self->client().request(QStringLiteral("tools/call"),
                                           { { QStringLiteral("name"), name },
                                             { QStringLiteral("arguments"), args.object() } });
            Options options = self->m_options;
            options.image.clear(); // a script's images each get a name of their own
            const ToolOutput output = saveToolOutput(result, options);
            QJsonObject value = result.value(QStringLiteral("structuredContent")).toObject();
            value.insert(QStringLiteral("text"), output.text);
            value.insert(QStringLiteral("images"), QJsonArray::fromStringList(output.images));
            answer.insert(QStringLiteral("result"), value);
            if (result.value(QStringLiteral("isError")).toBool()) {
                answer.insert(QStringLiteral("error"),
                              QStringLiteral("%1: %2").arg(name, output.text));
            } else if (name == QLatin1StringView("input_gamepad")) {
                self->notePad(args.object(), output.text);
            }
        } catch (const Exit &e) {
            answer.insert(QStringLiteral("error"), QStringLiteral("%1: %2").arg(name, e.message));
        } catch (const std::exception &e) {
            answer.insert(QStringLiteral("error"),
                          QStringLiteral("%1: %2").arg(name, QString::fromUtf8(e.what())));
        }
        return self->fromJson(answer);
    }

    /// @brief `__sonde.fail(message)`: a check failed; ends the script with status 4.
    static JSValue nativeFail(JSContext *ctx, JSValueConst /*thisValue*/, int argc,
                              JSValueConst *argv)
    {
        Runner *self = of(ctx);
        const QString message = argc > 0 ? self->string(argv[0]) : QStringLiteral("check failed");
        return self->end(
                kCheckFailedStatus,
                QStringLiteral("sonde run: %1: check failed: %2").arg(self->m_fileName, message));
    }

    /// @brief `__sonde.log(text)`: prints a line on standard error.
    static JSValue nativeLog(JSContext *ctx, JSValueConst /*thisValue*/, int argc,
                             JSValueConst *argv)
    {
        printError(argc > 0 ? of(ctx)->string(argv[0]) : QString());
        return JS_UNDEFINED;
    }

    /// @brief `__sonde.sleep(ms)`.
    static JSValue nativeSleep(JSContext *ctx, JSValueConst /*thisValue*/, int argc,
                               JSValueConst *argv)
    {
        double ms = 0;
        if (argc > 0 && JS_ToFloat64(ctx, &ms, argv[0]) < 0)
            return JS_EXCEPTION;
        if (ms > 0)
            QThread::msleep(static_cast<unsigned long>(ms));
        return JS_UNDEFINED;
    }

    /// @brief `__sonde.start(build, args, wrong)`: `sonde start`, with @c args, a JSON array of
    ///        strings, after "run"'s (design 0175); a failure ends the script with its status.
    ///        A non-empty @c wrong is the prelude's: the script called it wrongly.
    static JSValue nativeStart(JSContext *ctx, JSValueConst /*thisValue*/, int argc,
                               JSValueConst *argv)
    {
        Runner *self = of(ctx);
        if (argc > 2) {
            if (const QString wrong = self->string(argv[2]); !wrong.isEmpty())
                return self->end(3, wrong);
        }
        const bool build = argc == 0 || JS_ToBool(ctx, argv[0]) != 0;
        QStringList extra;
        if (argc > 1) {
            const QJsonArray args = QJsonDocument::fromJson(self->string(argv[1]).toUtf8()).array();
            for (const auto &a : args)
                extra.append(a.toString());
        }
        try {
            const Project project = findProject(self->m_options.config, self->m_options.app);
            start(loadConfig(project), project, build, extra);
        } catch (const Exit &e) {
            return self->end(e.status, e.message);
        }
        self->m_started = true;
        self->m_client.reset();
        return JS_UNDEFINED;
    }

    /// @brief `__sonde.stop()`: `sonde stop`.
    static JSValue nativeStop(JSContext *ctx, JSValueConst /*thisValue*/, int /*argc*/,
                              JSValueConst * /*argv*/)
    {
        Runner *self = of(ctx);
        try {
            stop(findProject(self->m_options.config, self->m_options.app));
        } catch (const Exit &e) {
            return self->end(e.status, e.message);
        }
        self->m_started = false;
        self->m_client.reset();
        return JS_UNDEFINED;
    }

    Options m_options; ///< The options before the command.
    QString m_fileName; ///< The script's file name, as given.
    JSRuntime *m_rt = nullptr; ///< The engine.
    JSContext *m_ctx = nullptr; ///< The script's realm.
    std::optional<Client> m_client; ///< See client().
    bool m_started = false; ///< Whether the script started the application and didn't stop it.
    QList<QJsonObject> m_heldIn; ///< The windows where input_keys held keys down.
    QList<QJsonObject> m_padsIn; ///< The gamepads input_gamepad plugged in, and where.
    QList<QJsonObject> m_buttonsIn; ///< The mouse buttons input_click held, and where.
    std::optional<int> m_endStatus; ///< Set when the script was ended (see end()).
    QString m_endMessage; ///< Printed when it was.
};

} // namespace

const char *scriptPrelude()
{
    return kPrelude;
}

void runScriptCommand(const Options &before, const QStringList &arguments)
{
    // The options may also come between `run` and the script (design 0067).
    Options options = before;
    QStringList args = arguments;
    takeOptionsBeforePositional(args, options);
    // With --bisect, every way of not getting to an answer is "can't test this commit".
    const bool bisect = args.contains(QStringLiteral("--bisect"));
    int status = 0;
    try {
        const ArgumentSpec &spec = command(QStringLiteral("run"))->spec;
        const Arguments parsed = parseArguments(spec, args);
        if (parsed.positionals.isEmpty())
            usageError(spec, QStringLiteral("the script is required"));
        const QString fileName = parsed.positionals.first();
        QByteArray source;
        if (fileName == QLatin1StringView("-")) {
            QFile in;
            if (!in.open(stdin, QIODevice::ReadOnly))
                fail(QStringLiteral("cannot read standard input"));
            source = in.readAll();
        } else {
            QFile file(fileName);
            if (!file.open(QIODevice::ReadOnly))
                fail(QStringLiteral("cannot read %1: %2").arg(fileName, file.errorString()));
            source = file.readAll();
        }
        Runner runner(options);
        status = runner.run(source, fileName, parsed.positionals.mid(1));
    } catch (const Exit &e) {
        if (!bisect || e.status == 0)
            throw;
        throw Exit(e.message, kBisectSkip);
    }
    if (bisect && status != 0)
        status = status == kCheckFailedStatus ? 1 : kBisectSkip;
    exitWith(status);
}

} // namespace Sonde::Cli
