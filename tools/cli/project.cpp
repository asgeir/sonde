/// @file project.cpp
/// @brief A project's files under `.sonde/`, and its configuration (design 0028).

#include "project.h"

#include "common.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>

#include <algorithm>
#include <cmath>

namespace Sonde::Cli {

namespace {

/// @brief The configuration file of a project set up before Sonde 0.5.
constexpr QLatin1StringView kOldConfigName{ ".qtmcp-run.json" };
/// @brief The longest readyTimeout: a day.
constexpr int kMaxReadyTimeoutSeconds = 86400;

/// @brief What `.sonde/.gitignore` holds.
constexpr QLatin1StringView kGitignore{
    "# Written by sonde (design 0028): this machine's files.\nlocal.json\nstate/\n"
};

/// @brief The project of the configuration file @p explicitConfig, or else the first one
///        here or above, without its application. Fails if there is none.
Project findRoot(const QString &explicitConfig);

/// @brief Skips the whitespace at @p at in @p json.
void skipSpace(const QByteArray &json, qsizetype &at)
{
    while (at < json.size()
           && (json.at(at) == ' ' || json.at(at) == '\t' || json.at(at) == '\n'
               || json.at(at) == '\r'))
        ++at;
}

/// @brief The string that starts at @p at in @p json, which is at its opening quote; moves
///        @p at past it.
QString scanString(const QByteArray &json, qsizetype &at)
{
    const qsizetype start = at++;
    while (at < json.size() && json.at(at) != '"')
        at += json.at(at) == '\\' ? 2 : 1;
    ++at;
    // The JSON parser decodes its escapes.
    const QByteArray array = '[' + json.mid(start, at - start) + ']';
    return QJsonDocument::fromJson(array).array().at(0).toString();
}

/// @brief Moves @p at past the JSON value that starts there, in text already parsed as JSON.
void skipValue(const QByteArray &json, qsizetype &at)
{
    skipSpace(json, at);
    if (at >= json.size())
        return;
    if (json.at(at) == '"') {
        scanString(json, at);
        return;
    }
    if (json.at(at) == '{' || json.at(at) == '[') {
        int depth = 0;
        while (at < json.size()) {
            const char c = json.at(at);
            if (c == '"') {
                scanString(json, at);
                continue;
            }
            ++at;
            if (c == '{' || c == '[') {
                ++depth;
            } else if ((c == '}' || c == ']') && --depth == 0) {
                return;
            }
        }
        return;
    }
    while (at < json.size() && json.at(at) != ',' && json.at(at) != '}' && json.at(at) != ']')
        ++at;
}

/// @brief The keys of the object that starts at @p at in @p json, in order; moves @p at past
///        it. Empty if no object starts there.
QStringList scanKeys(const QByteArray &json, qsizetype &at)
{
    QStringList keys;
    skipSpace(json, at);
    if (at >= json.size() || json.at(at) != '{')
        return keys;
    ++at;
    while (true) {
        skipSpace(json, at);
        if (at >= json.size() || json.at(at) != '"')
            return keys; // '}' of an empty object, or the end
        keys << scanString(json, at);
        skipSpace(json, at);
        ++at; // ':'
        skipValue(json, at);
        skipSpace(json, at);
        if (at >= json.size() || json.at(at) != ',')
            return keys;
        ++at;
    }
}

/// @brief Whether @p name can be an application's: a directory's name in `.sonde/state/`.
bool isAppName(const QString &name)
{
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-][A-Za-z0-9._-]*$"));
    return valid.match(name).hasMatch();
}

/// @brief What is wrong with the "apps" of @p config, read from @p path, or an empty string.
QString appsError(const QJsonObject &config, const QString &path)
{
    const QJsonValue apps = config.value(QStringLiteral("apps"));
    if (apps.isUndefined())
        return { };
    if (!apps.isObject() || apps.toObject().isEmpty()) {
        return QStringLiteral("%1: \"apps\" must be an object of applications, by name").arg(path);
    }
    const QJsonObject all = apps.toObject();
    for (auto it = all.begin(); it != all.end(); ++it) {
        if (!isAppName(it.key())) {
            return QStringLiteral("%1: \"%2\" can't name an application: use letters, digits, "
                                  "'.', '_' and '-'")
                    .arg(path, it.key());
        }
        if (!it.value().isObject()) {
            return QStringLiteral("%1: \"apps\": \"%2\" must be an object of settings")
                    .arg(path, it.key());
        }
    }
    return { };
}

/// @brief The chooser setAppChooser() set, and its answer once it has given one.
struct AppChoice
{
    std::function<QString(const Project &)> chooser; ///< Picks an application.
    std::optional<QString> chosen; ///< What it picked, asked once.
};

/// @brief The process's AppChoice.
AppChoice &appChoice()
{
    static AppChoice c;
    return c;
}

/// @brief @p project with its application: @p app, or else the chooser's if @p pick lets it
///        (design 0170), or else the configuration's default. Fails if @p app isn't one of
///        the configuration's.
Project withApp(Project project, const QString &app, Pick pick)
{
    const QStringList names = appNames(project);
    if (names.isEmpty()) {
        if (!app.isEmpty()) {
            fail(QStringLiteral("--app %1: %2 names no applications (\"apps\"; see sonde "
                                "--help)")
                         .arg(app, nativePath(project.config())));
        }
        return project;
    }
    if (!app.isEmpty() && !names.contains(app)) {
        fail(QStringLiteral("--app %1: %2 names %3")
                     .arg(app, nativePath(project.config()), names.join(QStringLiteral(", "))));
    }
    if (!app.isEmpty()) {
        project.app = app;
        return project;
    }
    AppChoice &choice = appChoice();
    if (!choice.chooser || pick == Pick::Default) {
        project.app = names.first();
        return project;
    }
    if (!choice.chosen)
        choice.chosen = choice.chooser(project);
    project.app = *choice.chosen;
    return project;
}

/// @brief Whether @p value is a list of strings.
bool isStringList(const QJsonValue &value)
{
    if (!value.isArray())
        return false;
    const QJsonArray array = value.toArray();
    return std::all_of(array.begin(), array.end(),
                       [](const QJsonValue &v) { return v.isString(); });
}

} // namespace

void Project::makeState() const
{
    // sonde deletes and writes in it (the images, the pid): a link a checkout committed
    // there would have it do so wherever the link leads. An application's directory is
    // inside .sonde/state, which may be the link (design 0159).
    const QString shared = root + QStringLiteral("/.sonde/state");
    for (const QString &dir :
         app.isEmpty() ? QStringList{ shared } : QStringList{ shared, state() }) {
        if (const QFileInfo info(dir); info.isSymLink() || info.isJunction()) {
            fail(QStringLiteral("%1 is a link: sonde keeps this machine's state there, in a "
                                "directory of its own. Remove the link.")
                         .arg(nativePath(dir)));
        }
    }
    QDir().mkpath(state());
    QFile ignore(root + QStringLiteral("/.sonde/.gitignore"));
    if (!ignore.exists() && ignore.open(QIODevice::WriteOnly | QIODevice::Text))
        ignore.write(QByteArray(kGitignore.data(), kGitignore.size()));
}

QStringList orderedKeys(const QByteArray &json, QLatin1StringView member)
{
    qsizetype at = 0;
    skipSpace(json, at);
    if (at >= json.size() || json.at(at) != '{')
        return { };
    ++at;
    while (true) {
        skipSpace(json, at);
        if (at >= json.size() || json.at(at) != '"')
            return { };
        const QString key = scanString(json, at);
        skipSpace(json, at);
        ++at; // ':'
        if (key == member)
            return scanKeys(json, at);
        skipValue(json, at);
        skipSpace(json, at);
        if (at >= json.size() || json.at(at) != ',')
            return { };
        ++at;
    }
}

QStringList appNames(const Project &project)
{
    const QJsonObject config = readJsonObject(project.config());
    if (const QString error = appsError(config, nativePath(project.config())); !error.isEmpty())
        fail(error);
    if (!config.contains(QStringLiteral("apps")))
        return { };
    QFile f(project.config());
    if (!f.open(QIODevice::ReadOnly)) {
        fail(QStringLiteral("cannot read %1: %2")
                     .arg(nativePath(project.config()), f.errorString()));
    }
    // A JSON parser that kept the order would do; QJsonObject's keys come sorted.
    return orderedKeys(f.readAll(), QLatin1StringView("apps"));
}

void setAppChooser(std::function<QString(const Project &project)> chooser)
{
    appChoice() = AppChoice{ std::move(chooser), std::nullopt };
}

Project findProject(const QString &explicitConfig, const QString &app, Pick pick)
{
    return withApp(findRoot(explicitConfig), app, pick);
}

std::optional<Project> projectHere(const QString &explicitConfig, const QString &app, Pick pick)
{
    if (!explicitConfig.isEmpty())
        return findProject(explicitConfig, app, pick);
    QDir here = QDir::current();
    do {
        if (QFileInfo(here.filePath(QStringLiteral(".sonde/config.json"))).isFile())
            return withApp(Project{ here.absolutePath(), { } }, app, pick);
    } while (here.cdUp());
    return std::nullopt;
}

namespace {

Project findRoot(const QString &explicitConfig)
{
    if (!explicitConfig.isEmpty()) {
        const QString path = QDir::cleanPath(QDir::current().absoluteFilePath(explicitConfig));
        if (!QFileInfo(path).isFile())
            fail(QStringLiteral("no configuration file %1").arg(explicitConfig));
        const QFileInfo file(path);
        if (QFileInfo(file.path()).fileName() != kProjectDir
            || file.fileName() != QLatin1StringView("config.json")) {
            fail(QStringLiteral("%1: expected a .sonde/config.json").arg(explicitConfig));
        }
        return { QFileInfo(file.path()).path(), { } };
    }
    QDir here = QDir::current();
    while (true) {
        if (QFileInfo(here.filePath(QStringLiteral(".sonde/config.json"))).isFile())
            return { here.absolutePath(), { } };
        if (QFileInfo(here.filePath(kOldConfigName)).isFile()) {
            fail(QStringLiteral("%1 is a project set up before Sonde 0.5: run `sonde migrate` to "
                                "move its files to .sonde/")
                         .arg(nativePath(here.filePath(kOldConfigName))));
        }
        if (!here.cdUp()) {
            QString message = QStringLiteral(
                    "no .sonde/config.json here or in a parent directory (see sonde --help)");
            if (const QString hint = localSocketHint(); !hint.isEmpty()) {
                message += QStringLiteral("\nTo call an application's tools without a project, "
                                          "use --local NAME. ")
                        + hint;
            }
            fail(message);
        }
    }
}

} // namespace

QJsonObject readJsonObject(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        fail(QStringLiteral("cannot read %1: %2").arg(nativePath(path), f.errorString()));
    QString error;
    const auto value = parseJson(f.readAll(), &error);
    if (!value)
        fail(QStringLiteral("cannot read %1: %2").arg(nativePath(path), error));
    if (!value->isObject())
        fail(QStringLiteral("%1: expected a JSON object").arg(nativePath(path)));
    return value->toObject();
}

QJsonObject mergeConfig(QJsonObject config, const QJsonObject &local)
{
    QJsonObject env = config.value(QStringLiteral("env")).toObject();
    const QJsonObject localEnv = local.value(QStringLiteral("env")).toObject();
    for (auto it = localEnv.begin(); it != localEnv.end(); ++it)
        env.insert(it.key(), it.value());
    for (auto it = local.begin(); it != local.end(); ++it)
        config.insert(it.key(), it.value());
    if (!env.isEmpty())
        config.insert(QStringLiteral("env"), env);
    return config;
}

QString configError(const QJsonObject &config, const QString &path)
{
    const QJsonValue run = config.value(QStringLiteral("run"));
    if (!isStringList(run) || run.toArray().isEmpty())
        return QStringLiteral("%1: \"run\" must be a non-empty list of strings").arg(path);
    const QJsonValue build = config.value(QStringLiteral("build"));
    if (!build.isNull() && !build.isUndefined() && !isStringList(build))
        return QStringLiteral("%1: \"build\" must be a list of strings").arg(path);
    if (!config.contains(QStringLiteral("local")) && !config.contains(QStringLiteral("http"))) {
        return QStringLiteral("%1: set \"local\" (a socket name) and/or \"http\" (a port)")
                .arg(path);
    }
    if (const QJsonValue inject = config.value(QStringLiteral("inject")); !inject.isUndefined()
        && !inject.isBool() && (!inject.isString() || inject.toString().isEmpty())) {
        return QStringLiteral("%1: \"inject\" must be true, false or the path of "
                              "libsonde-inject")
                .arg(path);
    }
    // sonde start converts it to milliseconds as an integer: a day at most always fits.
    if (const QJsonValue ready = config.value(QStringLiteral("readyTimeout"));
        !ready.isUndefined()) {
        bool ok = ready.isDouble();
        double seconds = ready.toDouble();
        if (ready.isString())
            seconds = ready.toString().trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(seconds) || seconds < 0 || seconds > kMaxReadyTimeoutSeconds) {
            return QStringLiteral("%1: \"readyTimeout\" must be a number of seconds from 0 to %2")
                    .arg(path)
                    .arg(kMaxReadyTimeoutSeconds);
        }
    }
    return { };
}

QJsonObject loadConfig(const Project &project)
{
    // An application's settings go over its file's shared ones, as local.json's go over
    // config.json's (design 0159).
    const auto ofApp = [&project](QJsonObject file) {
        const QJsonObject app =
                file.value(QStringLiteral("apps")).toObject().value(project.app).toObject();
        file.remove(QStringLiteral("apps"));
        return project.app.isEmpty() ? file : mergeConfig(file, app);
    };
    const QJsonObject shared = readJsonObject(project.config());
    if (const QString error = appsError(shared, nativePath(project.config())); !error.isEmpty())
        fail(error);
    QJsonObject config = ofApp(shared);
    if (QFileInfo(project.local()).isFile()) {
        const QJsonObject local = readJsonObject(project.local());
        if (const QJsonValue apps = local.value(QStringLiteral("apps"));
            !apps.isUndefined() && !apps.isObject()) {
            fail(QStringLiteral("%1: \"apps\" must be an object of applications, by name")
                         .arg(nativePath(project.local())));
        }
        config = mergeConfig(config, ofApp(local));
    }
    const QString error = configError(config, nativePath(project.config()));
    if (!error.isEmpty())
        fail(error);
    return config;
}

} // namespace Sonde::Cli
