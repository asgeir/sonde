/// @file qmltemplatetools.cpp
/// @brief ui_template_list, ui_template_save and ui_template_delete: the QML template libraries
///        (design 0023).

#include "instance_p.h"
#include "qmltemplates_p.h"
#include "server_p.h"

#include <sonde/schema.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QSaveFile>

namespace Sonde {

using namespace QmlTemplates;

namespace {

/// @brief The names of the templates in @p dir, or with @p component of its components,
///        value visualisers (components/values/, as "values/<Type>") included.
QStringList libraryNames(const QString &dir, bool component)
{
    QStringList out;
    const QStringList subdirs = component
            ? QStringList{ QStringLiteral("components"), QStringLiteral("components/values") }
            : QStringList{ QString() };
    for (const QString &sub : subdirs) {
        const QDir d(sub.isEmpty() ? dir : dir + u'/' + sub);
        const QString prefix = sub == QLatin1StringView("components/values")
                ? QStringLiteral("values/")
                : QString();
        for (const QString &fileName :
             d.entryList({ QStringLiteral("*.qml") }, QDir::Files, QDir::Name)) {
            const QString name = prefix + fileName.chopped(4);
            if (component ? isComponentName(name) : isTemplateName(name))
                out << name;
        }
    }
    return out;
}

/// @brief Every template and component in every library, in the order ui_open searches
///        them: project, user, then the compiled-in ones. A template is hidden by one of the
///        same name in an earlier library.
QList<LibraryFile> scanLibraries(const Locations &where)
{
    QList<LibraryFile> files;
    QSet<QString> seen;
    const auto add = [&](LibraryFile f) {
        if (!f.component) {
            f.hidden = seen.contains(f.name);
            seen.insert(f.name);
        }
        files << f;
    };
    for (const Library library : { Library::Project, Library::User }) {
        const QString dir = where.directory(library);
        for (const bool component : { false, true }) {
            const QStringList names = dir.isEmpty() ? QStringList() : libraryNames(dir, component);
            for (const QString &name : names)
                add(readLibraryFile(where, name, library, component));
        }
    }
    for (const CompiledLibrary &library : compiledLibraries()) {
        for (const bool component : { false, true }) {
            for (const QString &name : libraryNames(library.root, component)) {
                if (auto f = readCompiledFile(library, name, component))
                    add(*f);
            }
        }
    }
    return files;
}

/// @brief @p f as JSON, for ui_template_list' structured content.
QJsonObject listJson(const LibraryFile &f)
{
    QJsonObject o{ { QStringLiteral("name"), f.name },
                   { QStringLiteral("library"), f.libraryLabel() },
                   { QStringLiteral("path"), f.path },
                   { QStringLiteral("compiledIn"), !f.compiled.isEmpty() },
                   { QStringLiteral("trusted"), f.untrusted.isEmpty() },
                   { QStringLiteral("hidden"), f.hidden } };
    if (!f.untrusted.isEmpty())
        o.insert(QStringLiteral("untrusted"), f.untrusted);
    if (f.component)
        return o;
    if (!f.header) {
        o.insert(QStringLiteral("headerError"), f.headerError);
        return o;
    }
    QJsonArray objects;
    for (const ObjectSlot &s : std::as_const(f.header->objects)) {
        objects.append(QJsonObject{ { QStringLiteral("name"), s.name },
                                    { QStringLiteral("spec"), s.spec },
                                    { QStringLiteral("optional"), s.optional } });
    }
    QJsonArray params;
    for (const ParamSlot &p : std::as_const(f.header->params)) {
        params.append(QJsonObject{ { QStringLiteral("name"), p.name },
                                   { QStringLiteral("default"), p.defaultValue },
                                   { QStringLiteral("description"), p.description } });
    }
    o.insert(QStringLiteral("description"), f.header->description);
    o.insert(QStringLiteral("objects"), objects);
    o.insert(QStringLiteral("params"), params);
    if (!f.header->writtenFor.isEmpty())
        o.insert(QStringLiteral("writtenFor"), f.header->writtenFor);
    return o;
}

/// @brief Where the project library is, or why there is none, for replies.
QString projectLibraryLine(const Locations &where)
{
    if (where.project.isEmpty()) {
        return QStringLiteral("Project library: none (no checkout, a directory with .sonde "
                              "or .git, above the executable or the working "
                              "directory; set SONDE_QML_LIBRARY)");
    }
    return QStringLiteral("Project library: %1 (%2%3)")
            .arg(where.project, where.projectFoundBy,
                 QFileInfo(where.project).isDir() ? QString()
                                                  : QStringLiteral(", not created yet"));
}

/// @brief The library an argument names ("project" by default), or nothing with @p error set.
std::optional<Library> libraryArgument(const QJsonObject &args, QString *error)
{
    const QString name = args.value(QStringLiteral("library")).toString(QStringLiteral("project"));
    if (name == QLatin1StringView("project"))
        return Library::Project;
    if (name == QLatin1StringView("user"))
        return Library::User;
    for (const CompiledLibrary &compiled : compiledLibraries()) {
        if (compiled.name == name) {
            *error = QStringLiteral("The %1 library is compiled into the application, and "
                                    "read-only: save a changed copy, under another name, in "
                                    "'project' or 'user'")
                             .arg(name);
            return std::nullopt;
        }
    }
    *error = QStringLiteral("'library' is 'project' or 'user', not '%1'").arg(name);
    return std::nullopt;
}

/// @brief ui_template_list with a name: that file's source.
ToolResult readTemplate(const QJsonObject &args, const Locations &where)
{
    const QString name = args.value(QStringLiteral("name")).toString();
    const bool component = args.value(QStringLiteral("component")).toBool();
    const QString wanted = args.value(QStringLiteral("library")).toString();
    QString error;
    if (!checkName(name, component, &error))
        return ToolResult::error(error);
    const auto show = [](const LibraryFile &f) {
        QJsonObject json = listJson(f);
        json.insert(QStringLiteral("file"), f.path);
        json.insert(QStringLiteral("source"), QString::fromUtf8(f.data));
        return ToolResult::structured(json);
    };
    for (const Library library : { Library::Project, Library::User }) {
        if (!wanted.isEmpty() && wanted != libraryName(library))
            continue;
        const QString dir = where.directory(library);
        if (dir.isEmpty() || !QFileInfo::exists(filePath(dir, name, component)))
            continue;
        return show(readLibraryFile(where, name, library, component));
    }
    for (const CompiledLibrary &library : compiledLibraries()) {
        if (!wanted.isEmpty() && wanted != library.name)
            continue;
        if (const auto f = readCompiledFile(library, name, component))
            return show(*f);
    }
    return ToolResult::error(
            QStringLiteral("No %1 '%2' (see ui_template_list)")
                    .arg(component ? QStringLiteral("component") : QStringLiteral("template"),
                         name));
}

/// @brief Writes @p data to @p path, creating its directory.
bool writeFile(const QString &path, const QByteArray &data, QString *error)
{
    QSaveFile out(path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !out.open(QIODevice::WriteOnly)
        || out.write(data) != data.size() || !out.commit()) {
        *error = QStringLiteral("Cannot write %1: %2").arg(path, out.errorString());
        return false;
    }
    return true;
}

/// @brief The ui_template_list tool.
ToolResult listTemplates(const QJsonObject &args)
{
    const Locations where = locate();
    if (args.contains(QStringLiteral("name")))
        return readTemplate(args, where);
    const QList<LibraryFile> files = scanLibraries(where);
    QStringList compiledNames;
    for (const CompiledLibrary &library : compiledLibraries())
        compiledNames << library.name;
    QJsonArray templatesJson;
    QJsonArray componentsJson;
    for (const LibraryFile &f : files)
        (f.component ? componentsJson : templatesJson).append(listJson(f));
    const QString text =
            QStringLiteral("%1 Compiled-in libraries are read-only and need no trust. Open a "
                           "template with ui_open {\"template\": \"<name>\"}, settings in "
                           "params; templates import components with `import \"components\"`.")
                    .arg(projectLibraryLine(where));
    const QJsonObject structured{ { QStringLiteral("projectLibrary"), where.project },
                                  { QStringLiteral("userLibrary"), where.user },
                                  { QStringLiteral("trustFile"), where.trustFile },
                                  { QStringLiteral("compiledLibraries"),
                                    QJsonArray::fromStringList(compiledNames) },
                                  { QStringLiteral("templates"), templatesJson },
                                  { QStringLiteral("components"), componentsJson } };
    return ToolResult::structured(structured).setMessage(text);
}

/// @brief The ui_template_save tool.
ToolResult saveTemplate(const TemplateEngine &engine, const QJsonObject &args)
{
    const QString name = args.value(QStringLiteral("name")).toString();
    const bool component = args.value(QStringLiteral("component")).toBool();
    const QByteArray data = args.value(QStringLiteral("qml")).toString().toUtf8();
    QString error;
    const std::optional<Library> library = libraryArgument(args, &error);
    if (!library || !checkName(name, component, &error))
        return ToolResult::error(error);
    if (data.size() > kMaxFileBytes) {
        return ToolResult::error(QStringLiteral("The QML is %1 bytes; the most is %2")
                                         .arg(data.size())
                                         .arg(kMaxFileBytes));
    }
    if (!component && !parseHeader(QString::fromUtf8(data), &error))
        return ToolResult::error(QStringLiteral("Not saved. ") + error);
    const Locations where = locate();
    if (where.directory(*library).isEmpty()) {
        return ToolResult::error(projectLibraryLine(where)
                                 + QStringLiteral(". Save to library 'user' instead?"));
    }
    const QString path = filePath(where.directory(*library), name, component);
    if (QFileInfo::exists(path) && !args.value(QStringLiteral("replace")).toBool()) {
        return ToolResult::error(
                QStringLiteral("%1 exists; pass 'replace': true to overwrite it").arg(path));
    }
    if (!engine.compiles(data, path, &error))
        return ToolResult::error(QStringLiteral("Not saved: ") + error);
    if (!writeFile(path, data, &error))
        return ToolResult::error(error);

    TrustFile saved;
    saved.name = component ? QStringLiteral("components/%1.qml").arg(name) : name;
    saved.path = Instance::canonicalPath(path);
    saved.sha256 = sha256(data);
    const bool trusted = TrustStore(where.trustFile)
                                 .trust(QmlTemplates::trusted({ saved }), false, where.scopeKey(),
                                        QStringLiteral("saved"), &error);
    engine.clearCache();
    QString text =
            QStringLiteral("Saved %1 to %2. It is trusted in this checkout only.").arg(name, path);
    if (!trusted)
        text = QStringLiteral("Saved %1 to %2, but not trusted: %3").arg(name, path, error);
    text += component ? QStringLiteral(" Templates in the same library use it after "
                                       "`import \"components\"`.")
                      : QStringLiteral(" Open it with ui_open {\"template\": \"%1\"}.").arg(name);
    return ToolResult::text(text);
}

/// @brief The ui_template_delete tool.
ToolResult deleteTemplate(const TemplateEngine &engine, const QJsonObject &args)
{
    const QString name = args.value(QStringLiteral("name")).toString();
    const bool component = args.value(QStringLiteral("component")).toBool();
    QString error;
    const std::optional<Library> library = libraryArgument(args, &error);
    if (!library || !checkName(name, component, &error))
        return ToolResult::error(error);
    const Locations where = locate();
    const QString dir = where.directory(*library);
    const QString path = dir.isEmpty() ? QString() : filePath(dir, name, component);
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        return ToolResult::error(
                QStringLiteral("No %1 '%2' in the %3 library (see "
                               "ui_template_list)")
                        .arg(component ? QStringLiteral("component") : QStringLiteral("template"),
                             name, libraryName(*library)));
    }
    if (!QFile::remove(path))
        return ToolResult::error(QStringLiteral("Cannot delete %1").arg(path));
    engine.clearCache();
    return ToolResult::text(QStringLiteral("Deleted %1").arg(path));
}

} // namespace

void QmlTemplates::installTemplateTools(Server &server, const TemplateEngine &engine)
{
    const auto nameProperty = Schema::property(
            JsonType::String,
            QStringLiteral("Template name, or with component a component's type name."));
    const auto componentProperty =
            Schema::property(JsonType::Boolean, QStringLiteral("A component."));
    const auto libraryProperty =
            Schema::property(JsonType::String, QStringLiteral("'project' or 'user'."));

    ToolDefinition list;
    list.name = QStringLiteral("ui_template_list");
    list.profile = ToolProfile::Observe;
    list.title = QStringLiteral("List saved QML windows");
    list.description = QStringLiteral(
            "The saved QML windows (templates) and components: the project's, the user's, and "
            "compiled-in ones such as Sonde's instruments.");
    list.inputSchema = Schema::object({ { QStringLiteral("name"), nameProperty },
                                        { QStringLiteral("component"), componentProperty },
                                        { QStringLiteral("library"), libraryProperty } });
    list.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(list, [](const QJsonObject &args) { return listTemplates(args); });

    ToolDefinition save;
    save.name = QStringLiteral("ui_template_save");
    save.title = QStringLiteral("Save a QML window");
    save.description = QStringLiteral(
            "Save a QML window as a template, to open with ui_open {\"template\": name}, or a "
            "component for the templates of the same library. What you save is trusted in this "
            "checkout only. Save when the user asks for something reusable.");
    save.inputSchema =
            Schema::object({ { QStringLiteral("name"), nameProperty },
                             { QStringLiteral("qml"),
                               Schema::property(JsonType::String, QStringLiteral("The QML.")) },
                             { QStringLiteral("library"), libraryProperty },
                             { QStringLiteral("component"), componentProperty },
                             { QStringLiteral("replace"),
                               Schema::property(JsonType::Boolean,
                                                QStringLiteral("Overwrite an existing file.")) } },
                           { QStringLiteral("name"), QStringLiteral("qml") });
    server.addTool(save, [engine](const QJsonObject &args) { return saveTemplate(engine, args); });

    ToolDefinition remove;
    remove.name = QStringLiteral("ui_template_delete");
    remove.title = QStringLiteral("Delete a saved QML window");
    remove.description = QStringLiteral("Delete a template or component from a library.");
    remove.inputSchema = Schema::object({ { QStringLiteral("name"), nameProperty },
                                          { QStringLiteral("library"), libraryProperty },
                                          { QStringLiteral("component"), componentProperty } },
                                        { QStringLiteral("name") });
    server.addTool(remove,
                   [engine](const QJsonObject &args) { return deleteTemplate(engine, args); });
}

} // namespace Sonde
