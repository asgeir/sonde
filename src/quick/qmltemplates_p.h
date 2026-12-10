#pragma once

/// @file qmltemplates_p.h
/// @brief The QML template libraries, their headers, and the trust store (design 0023).

#include "trust_p.h"

#include <sonde/qmltemplatetrust.h>
#include <sonde/server.h>

#include <sonde/expected.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QUrl>
#include <QtCore/QList>
#include <QtCore/QMutex>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtQml/QQmlAbstractUrlInterceptor>

#include <functional>
#include <optional>

namespace Sonde {

/// @brief A request's shared state; TrustRequest is a handle to it.
class TrustRequestPrivate
{
public:
    /// @brief The answer: whether the user granted, and where.
    using Answer = std::function<void(bool granted, TrustScope scope)>;

    /// @brief Creates a request for @p files of @p templateName, answered through @p answer.
    static TrustRequest create(const QString &templateName, const QList<TrustFile> &files,
                               Answer answer);
    /// @brief Answers @p request (if it wasn't yet), without calling its answer function.
    static void expire(const TrustRequest &request);
    /// @brief Gives @p request to @p trust's approval, if it has one.
    static void ask(const QmlTemplateTrust *trust, const TrustRequest &request);

    QString templateName; ///< See TrustRequest::templateName().
    QList<TrustFile> files; ///< See TrustRequest::files().
    Answer answer; ///< Called once, by the first grant() or deny(); empty once answered.
};

namespace QmlTemplates {

// Where the libraries and the trust file are, and the trust store: in Core (trust_p.h),
// because the sonde command shares them.
using Trust::canonicalOrClean;
using Trust::filePath;
using Trust::Library;
using Trust::libraryName;
using Trust::Locations;
using Trust::sha256;
using Trust::TrustStore;

/// @brief Finds the libraries and the trust file now, searching for the project library above
///        the executable, then above the working directory.
Locations locate();

/// @brief @p files as the trust store records them.
QList<Trust::TrustedFile> trusted(const QList<TrustFile> &files);

/// @brief Most bytes in one template or component.
constexpr qsizetype kMaxFileBytes = qsizetype{ 256 } * 1024;

/// @brief An object a template expects, from its header.
struct ObjectSlot
{
    QString name; ///< The context property's name.
    QString spec; ///< The default object spec.
    bool optional = false; ///< Whether it may be missing (then it is null).
};

/// @brief A setting a template declares, from its header (design 0034).
struct ParamSlot
{
    QString name; ///< The setting's name, as `sonde.params` has it.
    QJsonValue defaultValue; ///< Its default; its JSON type is the setting's type.
    QString description; ///< What it is for; may be empty.
};

/// @brief A template's header.
struct Header
{
    QString description; ///< One line, required.
    QList<ObjectSlot> objects; ///< The objects it expects.
    QList<ParamSlot> params; ///< The settings it takes.
    QString writtenFor; ///< The application it was written for, if given.
};

/// @brief The settings for a window from @p header's defaults and the call's @p given:
///        unknown names and values of another type are errors (design 0034). Without a
///        header (QML text), @p given as it is.
std::optional<QJsonObject> windowParams(const Header *header, const QJsonObject &given,
                                        QString *error);

/// @brief A library compiled into the application as Qt resources: read-only, and needing no
///        trust (design 0034). `sonde` is Sonde's own, always last.
struct CompiledLibrary
{
    QString name; ///< Its name, as ui_template_list shows it.
    QString root; ///< Its resource directory, such as ":/sonde/instruments".
};

/// @brief The compiled-in libraries, in the order they are searched: the application's, in
///        the order they were added, then Sonde's own.
QList<CompiledLibrary> compiledLibraries();

/// @brief Registers a compiled-in library (addTemplateLibrary()).
Expected<void> registerCompiledLibrary(const QString &name, const QString &root);

/// @brief Reads the header at the top of @p qml.
/// @return The header, or nothing with @p error set.
std::optional<Header> parseHeader(const QString &qml, QString *error);

/// @brief Whether @p name can be a template's name: `[a-z0-9][a-z0-9-]*`, at most 64.
bool isTemplateName(const QString &name);
/// @brief Whether @p name can be a component's name: a QML type name, at most 64.
bool isComponentName(const QString &name);
/// @brief Whether @p name can be the name of an object a template is given.
bool isObjectName(const QString &name);

/// @brief Checks every file the QML engine loads from a library against the trust store.
///
/// An untrusted file is redirected to a URL that can't load, and recorded, so
/// the caller can say which files need trust instead of passing on the QML
/// error. The engine may call intercept() from its loader thread.
class LibraryGuard : public QQmlAbstractUrlInterceptor
{
public:
    /// @brief Starts checking, for the libraries and store in @p where; clears the record.
    void begin(const Locations &where);
    /// @brief Stops checking.
    void end();
    /// @brief Passes @p path until the next begin(): the file a save compiles from its new
    ///        text, which the engine doesn't read from disk (design 0092).
    void allow(const QString &path);
    /// @brief The untrusted files recorded since begin().
    QList<TrustFile> untrusted() const;

    /// @brief Checks @p path now, as intercept() would, recording it if it isn't trusted.
    ///        @return Whether it is trusted.
    bool check(const QString &path) { return check(path, true); }
    /// @brief Whether @p path is trusted, without recording it (looking for a file that may be
    ///        passed over, such as a value visualiser).
    bool isTrusted(const QString &path) { return check(path, false); }

    /// @brief See QQmlAbstractUrlInterceptor.
    QUrl intercept(const QUrl &path, DataType type) override;

private:
    /// @brief Checks @p path; records it if it isn't trusted and @p record.
    bool check(const QString &path, bool record);

    mutable QMutex m_mutex; ///< Guards everything below.
    bool m_active = false; ///< Whether files are checked.
    Locations m_where; ///< The libraries and store being checked against.
    QString m_allowed; ///< A canonical path passed without checking; see allow().
    QList<TrustFile> m_untrusted; ///< What was refused since begin().
};

/// @brief A template or component found in a library.
struct LibraryFile
{
    QString name; ///< Template name, or component type name.
    Library library = Library::Project; ///< Which library it is in.
    QString path; ///< Its file.
    bool component = false; ///< Whether it is a component.
    QByteArray data; ///< Its content.
    std::optional<Header> header; ///< A template's header, if it parses.
    QString headerError; ///< Why a template's header doesn't parse.
    QString untrusted; ///< Why it isn't trusted here; empty if it is.
    bool hidden = false; ///< A template hidden by one of the same name in an earlier library.
    QString compiled; ///< The compiled-in library it is in, or empty for project and user.

    /// @brief The name of its library: "project", "user", or a compiled-in one's.
    QString libraryLabel() const { return compiled.isEmpty() ? libraryName(library) : compiled; }
    /// @brief The URL the engine loads it from.
    QUrl url() const;
};

/// @brief Reads template or component @p name of compiled-in library @p library, if it has
///        one by that name.
std::optional<LibraryFile> readCompiledFile(const CompiledLibrary &library, const QString &name,
                                            bool component);

/// @brief Finds template @p name: in the project library, the user library, then the
///        compiled-in libraries, as ui_open does.
std::optional<LibraryFile> findTemplate(const Locations &where, const QString &name);

/// @brief Reads template or component @p name of @p library, with its header and trust.
LibraryFile readLibraryFile(const Locations &where, const QString &name, Library library,
                            bool component);

/// @brief Checks that @p name suits a template, or a component if @p component.
bool checkName(const QString &name, bool component, QString *error);

/// @brief The refusal for @p files, with the commands that trust them.
QString untrustedReply(const QString &templateName, const QList<TrustFile> &files,
                       const Locations &where);

/// @brief What the template tools need from ui_open's windows (qmlwindowtools.cpp).
struct TemplateEngine
{
    /// @brief Whether QML compiles as the file at a path would; if not, why, in the third argument.
    std::function<bool(const QByteArray &, const QString &, QString *)> compiles;
    /// @brief Forgets compiled QML, so the next load reads the files again.
    std::function<void()> clearCache;
};

/// @brief Registers ui_template_list, ui_template_save and ui_template_delete
///        (qmltemplatetools.cpp).
void installTemplateTools(Server &server, const TemplateEngine &engine);

} // namespace QmlTemplates

} // namespace Sonde
