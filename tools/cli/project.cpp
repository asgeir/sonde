/// @file project.cpp
/// @brief A project's files under `.sonde/`, and its configuration (design 0028).

#include "project.h"

#include "common.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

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
    // there would have it do so wherever the link leads.
    if (const QFileInfo info(state()); info.isSymLink() || info.isJunction()) {
        fail(QStringLiteral("%1 is a link: sonde keeps this machine's state there, in a "
                            "directory of its own. Remove the link.")
                     .arg(nativePath(state())));
    }
    QDir().mkpath(state());
    QFile ignore(root + QStringLiteral("/.sonde/.gitignore"));
    if (!ignore.exists() && ignore.open(QIODevice::WriteOnly | QIODevice::Text))
        ignore.write(QByteArray(kGitignore.data(), kGitignore.size()));
}

Project findProject(const QString &explicitConfig)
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
        return { QFileInfo(file.path()).path() };
    }
    QDir here = QDir::current();
    while (true) {
        if (QFileInfo(here.filePath(QStringLiteral(".sonde/config.json"))).isFile())
            return { here.absolutePath() };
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

std::optional<Project> projectHere(const QString &explicitConfig)
{
    if (!explicitConfig.isEmpty())
        return findProject(explicitConfig);
    QDir here = QDir::current();
    do {
        if (QFileInfo(here.filePath(QStringLiteral(".sonde/config.json"))).isFile())
            return Project{ here.absolutePath() };
    } while (here.cdUp());
    return std::nullopt;
}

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
    QJsonObject config = readJsonObject(project.config());
    if (QFileInfo(project.local()).isFile())
        config = mergeConfig(config, readJsonObject(project.local()));
    const QString error = configError(config, nativePath(project.config()));
    if (!error.isEmpty())
        fail(error);
    return config;
}

} // namespace Sonde::Cli
