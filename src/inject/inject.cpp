// Sonde in an application that doesn't embed it (design 0117): the system's loader puts this
// library into the process (LD_PRELOAD, DYLD_INSERT_LIBRARIES), and Qt's startup function
// starts a server once the application object exists.

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/server.h>

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QPair>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QtGlobal>

#include <dlfcn.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <variant>

#if defined(Q_OS_MACOS)
#  include <mach-o/dyld.h>
#else
#  include <link.h>
#endif

namespace {

/// @brief The loader's variable that put this library in.
#if defined(Q_OS_MACOS)
constexpr const char *kLoaderVariable = "DYLD_INSERT_LIBRARIES";
constexpr const char *kSuffix = ".dylib"; ///< A shared library's extension
#else
constexpr const char *kLoaderVariable = "LD_PRELOAD";
constexpr const char *kSuffix = ".so"; ///< A shared library's extension
#endif

/// @brief Sonde's variables, read and then removed (decision 5).
constexpr std::array<const char *, 4> kSondeVariables{ "SONDE_LOCAL", "SONDE_HTTP", "SONDE_TOKEN",
                                                       "SONDE_PROFILE" };

/// @brief Prints @p message on standard error, as "Sonde injected: ...".
void say(const QString &message)
{
    static_cast<void>(std::fprintf(stderr, "Sonde injected: %s\n", qPrintable(message)));
}

/// @brief This library's own path, from the loader.
QString ownPath()
{
    Dl_info info{ };
    if (dladdr(reinterpret_cast<const void *>(&ownPath), &info) == 0 || !info.dli_fname)
        return { };
    return QString::fromLocal8Bit(info.dli_fname);
}

/// @brief Removes this library from the loader's variable, keeping the others (an ASan
///        runtime), so that the application's children start without it (decision 5).
void forgetLoaderEntry(const QString &self)
{
    const QByteArray value = qgetenv(kLoaderVariable);
    if (value.isEmpty())
        return;
    // Linux takes ':' or spaces between entries; macOS ':' only, so a path there may hold
    // a space (the 1.17.0 review).
#if defined(Q_OS_MACOS)
    static const QRegularExpression separators(QStringLiteral(":"));
#else
    static const QRegularExpression separators(QStringLiteral("[: ]"));
#endif
    const QStringList entries = QString::fromLocal8Bit(value).split(separators, Qt::SkipEmptyParts);
    const QString ownName = QFileInfo(self).fileName();
    QStringList kept;
    for (const QString &entry : entries) {
        const bool ours =
                (!self.isEmpty()
                 && QFileInfo(entry).canonicalFilePath() == QFileInfo(self).canonicalFilePath())
                || QFileInfo(entry).fileName() == ownName;
        if (!ours)
            kept << entry;
    }
    if (kept.isEmpty()) {
        qunsetenv(kLoaderVariable);
    } else {
        qputenv(kLoaderVariable, kept.join(QLatin1Char(':')).toLocal8Bit());
    }
}

/// @brief Whether a library whose file name contains one of @p names is loaded.
bool loaded(const QList<QByteArray> &names)
{
#if defined(Q_OS_MACOS)
    const std::uint32_t count = _dyld_image_count();
    for (std::uint32_t i = 0; i < count; ++i) {
        const QByteArray path(_dyld_get_image_name(i));
        for (const QByteArray &name : names) {
            if (path.contains(name))
                return true;
        }
    }
    return false;
#else
    struct Search
    {
        const QList<QByteArray> *names;
        bool found;
    } search{ &names, false };
    dl_iterate_phdr(
            [](dl_phdr_info *info, size_t, void *data) {
                auto *s = static_cast<Search *>(data);
                const QByteArray path(info->dlpi_name ? info->dlpi_name : "");
                for (const QByteArray &name : *s->names) {
                    if (path.contains(name))
                        s->found = true;
                }
                return s->found ? 1 : 0;
            },
            &search);
    return search.found;
#endif
}

#if !defined(Q_OS_MACOS)
/// @brief Whether the main program's loaded headers hold Sonde::Core's ELF note (owner
///        "Sonde", type 1), which server.cpp puts in every program that has a server.
bool mainProgramHasSondeNote()
{
    bool found = false;
    dl_iterate_phdr(
            [](dl_phdr_info *info, size_t, void *data) {
                // The main program comes first; the rest aren't asked.
                for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
                    const ElfW(Phdr) &header = info->dlpi_phdr[i];
                    if (header.p_type != PT_NOTE)
                        continue;
                    // Notes in loaded memory: owner length, description length, type,
                    // owner and description, each padded to 4 bytes.
                    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
                    const auto *at =
                            reinterpret_cast<const char *>(info->dlpi_addr + header.p_vaddr);
                    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
                    const char *const end = at + header.p_memsz;
                    struct NoteHeader
                    {
                        std::uint32_t ownerSize;
                        std::uint32_t descriptionSize;
                        std::uint32_t type;
                    };
                    while (at + sizeof(NoteHeader) <= end) {
                        NoteHeader note{ };
                        std::memcpy(&note, at, sizeof note);
                        const char *const owner = at + sizeof note;
                        const std::uint32_t ownerPadded = (note.ownerSize + 3U) & ~3U;
                        const std::uint32_t descPadded = (note.descriptionSize + 3U) & ~3U;
                        if (owner + ownerPadded + descPadded > end)
                            break;
                        if (note.ownerSize == 6 && note.type == 1
                            && std::memcmp(owner, "Sonde", 6) == 0) {
                            *static_cast<bool *>(data) = true;
                            break;
                        }
                        at = owner + ownerPadded + descPadded;
                    }
                }
                return 1;
            },
            &found);
    return found;
}
#endif

/// @brief Whether the process has Sonde already, besides this library's: a shared Sonde
///        library, or Sonde's server in the main program (macOS executables export their
///        symbols; a Linux one does only when linked with -rdynamic). Then the application's
///        own server is the one to use, with its own tools (0117's implementation notes).
bool embedsSonde(const QString &self)
{
    if (loaded({ "libSondeCore.", "libSondeEmbedded." }))
        return true;
#if !defined(Q_OS_MACOS)
    // Sonde::Core's ELF note in the main program, which exports no symbols.
    if (mainProgramHasSondeNote())
        return true;
#endif
    // Sonde::Server::Server(QObject *), which every application that embeds Sonde calls.
    // macOS searches inserted libraries before the main program, so ask it alone; Linux
    // searches the main program first.
#if defined(Q_OS_MACOS)
    const void *server = dlsym(RTLD_MAIN_ONLY, "_ZN5Sonde6ServerC1EP7QObject");
#else
    const void *server = dlsym(RTLD_DEFAULT, "_ZN5Sonde6ServerC1EP7QObject");
#endif
    Dl_info info{ };
    if (!server || dladdr(server, &info) == 0 || !info.dli_fname)
        return false;
    return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).canonicalFilePath()
            != QFileInfo(self).canonicalFilePath();
}

/// @brief A part ("widgets", "quick"): a library next to this one with the toolkit's
///        integration, and its tools if it has any.
struct Part
{
    QString name; ///< "widgets" or "quick"
    void (*tools)(Sonde::Server &) = nullptr; ///< sondeInjectTools(), if the part has it
};

/// @brief Loads the part named @p name next to @p self and installs its integration.
/// @return The part, or why not.
std::variant<Part, QString> installPart(const QString &self, const QString &name)
{
    const QString path = QFileInfo(self).absolutePath() + QStringLiteral("/libsonde-inject-") + name
            + QString::fromLatin1(kSuffix);
    void *handle = dlopen(QFile::encodeName(path).constData(), RTLD_NOW | RTLD_LOCAL);
    // Qt's startup function runs on the main thread, before the application starts others.
    if (!handle)
        return QString::fromLocal8Bit(dlerror()); // NOLINT(concurrency-mt-unsafe)
    // Function pointers from dlsym(): there is no other way to get them.
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto integration = reinterpret_cast<void (*)()>(dlsym(handle, "sondeInjectIntegration"));
    Part part{ name,
               reinterpret_cast<void (*)(Sonde::Server &)>(dlsym(handle, "sondeInjectTools")) };
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    if (!integration)
        return QStringLiteral("%1 has no sondeInjectIntegration").arg(path);
    integration(); // kept loaded: its integration lives as long as the process
    return part;
}

/// @brief Says in app_info that the server was injected.
class InjectedIntegration : public Sonde::GuiIntegration
{
public:
    QString name() const override { return QStringLiteral("inject"); }
    QJsonObject appInfo() override { return { { QStringLiteral("injected"), true } }; }
};

/// @brief Qt's startup function: everything happens here, once the application object
///        exists and before main() goes on (decision 2).
void start()
{
    const QString self = ownPath();
    if (embedsSonde(self)) {
        // Its own server listens where the variables say, as without this library.
        forgetLoaderEntry(self);
        say(QStringLiteral("not started: this application embeds Sonde; its own server "
                           "listens"));
        return;
    }
    // Read, then forgotten, so that neither children nor an application that embeds Sonde
    // itself listen as well (decision 5).
    QList<QPair<QByteArray, QByteArray>> sonde;
    for (const char *name : kSondeVariables) {
        if (qEnvironmentVariableIsSet(name))
            sonde.append({ name, qgetenv(name) });
        qunsetenv(name);
    }
    forgetLoaderEntry(self);

    // Sonde uses Qt's private API, which only the Qt it was built with has (decision 4).
    if (qstrcmp(qVersion(), QT_VERSION_STR) != 0) {
        say(QStringLiteral("not started: this library was built for Qt %1, and the application "
                           "runs Qt %2")
                    .arg(QStringLiteral(QT_VERSION_STR), QString::fromLatin1(qVersion())));
        return;
    }
    if (sonde.isEmpty()) {
        say(QStringLiteral("not started: set SONDE_LOCAL or SONDE_HTTP"));
        return;
    }

    // The integrations of the Qt modules the process has (decision 3). A QML application may
    // load Qt Quick only with its first import, so Qt QML counts too.
    QList<Part> parts;
    const auto add = [&](const QString &name) {
        auto part = installPart(self, name);
        if (const auto *installed = std::get_if<Part>(&part)) {
            parts.append(*installed);
        } else {
            say(QStringLiteral("no %1 integration: %2").arg(name, std::get<QString>(part)));
        }
    };
    if (QCoreApplication::instance()->inherits("QApplication")
        || loaded({ "libQt6Widgets", "QtWidgets.framework" }))
        add(QStringLiteral("widgets"));
    if (loaded({ "libQt6Qml", "QtQml.framework", "libQt6Quick", "QtQuick.framework" }))
        add(QStringLiteral("quick"));
    Sonde::Gui::registerIntegration(std::make_unique<InjectedIntegration>());

    // listenFromEnvironment() reads the variables: back for as long as it does.
    for (const auto &[name, value] : sonde)
        qputenv(name.constData(), value);
    auto *server = new Sonde::Server(QCoreApplication::instance()); // closes with it
    Sonde::installStandardTools(*server);
    QStringList names;
    for (const Part &part : parts) {
        if (part.tools)
            part.tools(*server);
        names << part.name;
    }
    const bool listening = server->listenFromEnvironment();
    for (const auto &[name, value] : sonde)
        qunsetenv(name.constData());
    say(QStringLiteral("%1 (%2)").arg(listening ? QStringLiteral("listening")
                                                : QStringLiteral("not listening"),
                                      names.isEmpty() ? QStringLiteral("no toolkit integration")
                                                      : names.join(QStringLiteral(", "))));
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(start)
