/// @file qmltemplates.cpp
/// @brief The QML template libraries, their headers, and the trust store (design 0023).

#include "instance_p.h"
#include "qmltemplates_p.h"
#include "server_p.h"
#include "threadcheck_p.h"
#include "trust_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaMethod>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

namespace Sonde {

// --- TrustRequest -----------------------------------------------------------

TrustRequest TrustRequestPrivate::create(const QString &templateName, const QList<TrustFile> &files,
                                         Answer answer)
{
    auto state = std::make_shared<TrustRequestPrivate>();
    state->templateName = templateName;
    state->files = files;
    state->answer = std::move(answer);
    return TrustRequest(std::move(state));
}

void TrustRequestPrivate::expire(const TrustRequest &request)
{
    if (request.d)
        request.d->answer = { };
}

QString TrustRequest::templateName() const
{
    return d ? d->templateName : QString();
}

QList<TrustFile> TrustRequest::files() const
{
    return d ? d->files : QList<TrustFile>();
}

bool TrustRequest::isAnswered() const
{
    return !d || !d->answer;
}

void TrustRequest::grant(TrustScope scope) const
{
    if (!d || !d->answer)
        return;
    const TrustRequestPrivate::Answer answer = std::exchange(d->answer, { });
    answer(true, scope);
}

void TrustRequest::deny() const
{
    if (!d || !d->answer)
        return;
    const TrustRequestPrivate::Answer answer = std::exchange(d->answer, { });
    answer(false, TrustScope::Everywhere);
}

QmlTemplateTrust::QmlTemplateTrust(QObject *parent) : QObject(parent) { }

QmlTemplateTrust::~QmlTemplateTrust() = default;

void QmlTemplateTrust::setTrustApproval(TrustApproval approval)
{
    SONDE_CHECK_THREAD(this);
    m_approval = std::move(approval);
}

bool QmlTemplateTrust::hasApproval() const
{
    return static_cast<bool>(m_approval);
}

void TrustRequestPrivate::ask(const QmlTemplateTrust *trust, const TrustRequest &request)
{
    if (trust && trust->m_approval)
        trust->m_approval(request);
}

namespace QmlTemplates {

namespace {

/// @brief The first line of every template.
constexpr QStringView kMarker = u"// sonde-template";
/// @brief Longest template or component name.
constexpr qsizetype kMaxNameLength = 64;

/// @brief Parses an `object:` header value, "name[?] = spec", into @p slot.
bool parseObjectSlot(const QString &value, ObjectSlot *slot, QString *error)
{
    const qsizetype equals = value.indexOf(QLatin1Char('='));
    if (equals < 0) {
        *error = QStringLiteral("'object: %1' needs the form 'object: name = object spec'")
                         .arg(value);
        return false;
    }
    slot->name = value.left(equals).trimmed();
    slot->spec = value.mid(equals + 1).trimmed();
    slot->optional = slot->name.endsWith(QLatin1Char('?'));
    if (slot->optional)
        slot->name.chop(1);
    if (!isObjectName(slot->name)) {
        *error = QStringLiteral("'%1' can't be an object's name: use a lower-case identifier "
                                "other than 'sonde'")
                         .arg(slot->name);
        return false;
    }
    if (slot->spec.isEmpty()) {
        *error = QStringLiteral("object %1 has no object spec after '='").arg(slot->name);
        return false;
    }
    return true;
}

/// @brief Where the JSON value that starts at @p from in @p s ends (one past it), or -1 if it
///        doesn't end. Strings and brackets are followed, so the text after the value (a
///        setting's description) needs no separator.
qsizetype jsonValueEnd(QStringView s, qsizetype from)
{
    qsizetype i = from;
    if (i >= s.size())
        return -1;
    const QChar first = s.at(i);
    if (first != u'"' && first != u'[' && first != u'{') {
        while (i < s.size() && !s.at(i).isSpace()) // a number, true, false or null
            ++i;
        return i;
    }
    int depth = 0;
    bool inString = false;
    for (; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (inString) {
            if (c == u'\\') {
                ++i;
            } else if (c == u'"') {
                inString = false;
                if (depth == 0)
                    return i + 1; // a string on its own
            }
        } else if (c == u'"') {
            inString = true;
        } else if (c == u'[' || c == u'{') {
            ++depth;
        } else if ((c == u']' || c == u'}') && --depth == 0) {
            return i + 1;
        }
    }
    return -1;
}

/// @brief Parses a `param:` header value, "name = <JSON> <description>", into @p slot.
bool parseParamSlot(const QString &value, ParamSlot *slot, QString *error)
{
    const qsizetype equals = value.indexOf(QLatin1Char('='));
    if (equals < 0) {
        *error = QStringLiteral("'param: %1' needs the form 'param: name = <JSON default> "
                                "<description>'")
                         .arg(value);
        return false;
    }
    slot->name = value.left(equals).trimmed();
    static const QRegularExpression name(QStringLiteral("^[a-z_][A-Za-z0-9_]*$"));
    if (!name.match(slot->name).hasMatch()) {
        *error = QStringLiteral("'%1' can't be a setting's name: use an identifier starting "
                                "with a lower-case letter")
                         .arg(slot->name);
        return false;
    }
    const QStringView rest = QStringView(value).mid(equals + 1).trimmed();
    const qsizetype end = jsonValueEnd(rest, 0);
    QJsonParseError parseError{ };
    const QJsonDocument doc = end > 0
            ? QJsonDocument::fromJson(QStringLiteral("[%1]").arg(rest.left(end)).toUtf8(),
                                      &parseError)
            : QJsonDocument();
    if (end <= 0 || parseError.error != QJsonParseError::NoError || doc.array().size() != 1) {
        *error = QStringLiteral("setting %1's default isn't one JSON value: %2")
                         .arg(slot->name, rest.toString());
        return false;
    }
    slot->defaultValue = doc.array().first();
    slot->description = rest.mid(end).trimmed().toString();
    return true;
}

/// @brief Adds the header line `key: value` to @p header.
bool addHeaderLine(const QString &key, const QString &value, Header *header, QString *error)
{
    if (key == QLatin1StringView("param")) {
        ParamSlot slot;
        if (!parseParamSlot(value, &slot, error))
            return false;
        for (const ParamSlot &other : std::as_const(header->params)) {
            if (other.name == slot.name) {
                *error = QStringLiteral("setting %1 is named twice").arg(slot.name);
                return false;
            }
        }
        header->params << slot;
        return true;
    }
    if (key == QLatin1StringView("description")) {
        header->description = value;
    } else if (key == QLatin1StringView("written-for")) {
        header->writtenFor = value;
    } else if (key == QLatin1StringView("object")) {
        ObjectSlot slot;
        if (!parseObjectSlot(value, &slot, error))
            return false;
        for (const ObjectSlot &other : std::as_const(header->objects)) {
            if (other.name == slot.name) {
                *error = QStringLiteral("object %1 is named twice").arg(slot.name);
                return false;
            }
        }
        header->objects << slot;
    } else {
        *error = QStringLiteral("unknown header line '%1:' (known: description, object, "
                                "param, written-for)")
                         .arg(key);
        return false;
    }
    return true;
}

/// @brief Whether @p path is @p directory or inside it (both canonical).
bool isInside(const QString &path, const QString &directory)
{
    return !directory.isEmpty() && path.startsWith(directory + QLatin1Char('/'));
}

/// @brief The library a file is in, and the file's path through it, if it is in one.
///        A file reached through a library is in it even where a link there leads
///        elsewhere: otherwise a link committed to a checkout would skip the trust check.
///        @p canonical is the file's canonical path; @p where's libraries are canonical.
std::optional<std::pair<QString, QString>> namedIn(const QFileInfo &file, const QString &canonical,
                                                   const Locations &where)
{
    for (const QString &library : { where.project, where.user }) {
        if (isInside(canonical, library))
            return std::pair(library, canonical);
    }
    // The name as given: is one of the directories along it a library?
    const QString named = QDir::cleanPath(file.absoluteFilePath());
    QString dir = QFileInfo(named).path();
    while (true) {
        const QString real = Instance::canonicalPath(dir);
        for (const QString &library : { where.project, where.user }) {
            if (!library.isEmpty() && real == library)
                return std::pair(library, library + named.mid(dir.size()));
        }
        const QString parent = QFileInfo(dir).path();
        if (parent == dir)
            return std::nullopt;
        dir = parent;
    }
}

} // namespace

std::optional<Header> parseHeader(const QString &qml, QString *error)
{
    const QStringList lines = qml.split(QLatin1Char('\n'));
    const QStringView first =
            lines.isEmpty() ? QStringView() : QStringView(lines.first()).trimmed();
    if (first != kMarker) {
        *error = QStringLiteral("A template starts with the line '// sonde-template', then "
                                "'// description: <one line>', then optionally '// object: "
                                "<name> = <object spec>' lines (name? for an optional one), "
                                "'// param: <name> = <JSON default> <description>' lines and "
                                "'// written-for: <application>'");
        return std::nullopt;
    }
    Header header;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (!line.startsWith(QLatin1StringView("//")))
            break;
        const QString body = line.mid(2).trimmed();
        if (body.isEmpty())
            continue;
        const qsizetype colon = body.indexOf(QLatin1Char(':'));
        if (colon < 0) {
            *error = QStringLiteral("Header line %1 has no 'key:': %2").arg(i + 1).arg(line);
            return std::nullopt;
        }
        if (!addHeaderLine(body.left(colon).trimmed(), body.mid(colon + 1).trimmed(), &header,
                           error)) {
            *error = QStringLiteral("Header line %1: %2").arg(i + 1).arg(*error);
            return std::nullopt;
        }
    }
    if (header.description.isEmpty()) {
        *error = QStringLiteral("The header needs a '// description: <one line>' line");
        return std::nullopt;
    }
    return header;
}

bool isTemplateName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]*$"));
    return name.size() <= kMaxNameLength && pattern.match(name).hasMatch();
}

bool isComponentName(const QString &name)
{
    // A QML type name, or a value visualiser, values/<value type> (design 0034).
    static const QRegularExpression pattern(
            QStringLiteral("^([A-Z][A-Za-z0-9_]*|values/[A-Za-z_][A-Za-z0-9_]*)$"));
    return name.size() <= kMaxNameLength && pattern.match(name).hasMatch();
}

bool isObjectName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z_][A-Za-z0-9_]*$"));
    // `sonde` is the name the window gives its bridge object.
    return name != QLatin1StringView("sonde") && pattern.match(name).hasMatch();
}

std::optional<QJsonObject> windowParams(const Header *header, const QJsonObject &given,
                                        QString *error)
{
    if (!header)
        return given; // QML text: no declarations to check against
    QJsonObject params;
    QStringList names;
    for (const ParamSlot &slot : header->params) {
        params.insert(slot.name, slot.defaultValue);
        names << slot.name;
    }
    for (auto it = given.begin(); it != given.end(); ++it) {
        const auto slot = std::find_if(header->params.cbegin(), header->params.cend(),
                                       [&](const ParamSlot &p) { return p.name == it.key(); });
        if (slot == header->params.cend()) {
            *error = names.isEmpty()
                    ? QStringLiteral("params.%1: this template takes no settings").arg(it.key())
                    : QStringLiteral("params.%1: no such setting (there are: %2)")
                              .arg(it.key(), names.join(QStringLiteral(", ")));
            return std::nullopt;
        }
        if (!slot->defaultValue.isNull() && it.value().type() != slot->defaultValue.type()) {
            *error = QStringLiteral("params.%1 must be like its default, %2")
                             .arg(it.key(), jsonText(slot->defaultValue));
            return std::nullopt;
        }
        params.insert(it.key(), it.value());
    }
    return params;
}

namespace {

/// @brief Sonde's own compiled-in library: the instruments (design 0034).
constexpr QStringView kSondeLibraryRoot = u":/sonde/instruments";

/// @brief The libraries the application registered, in order (the GUI thread's).
QList<CompiledLibrary> &applicationLibraries()
{
    static QList<CompiledLibrary> libraries;
    return libraries;
}

} // namespace

QList<CompiledLibrary> compiledLibraries()
{
    QList<CompiledLibrary> all = applicationLibraries();
    all.append({ QStringLiteral("sonde"), kSondeLibraryRoot.toString() });
    return all;
}

Expected<void> registerCompiledLibrary(const QString &name, const QString &root)
{
    if (!isTemplateName(name)) {
        return failure(QStringLiteral("'%1' can't be a library's name: use lower-case letters, "
                                      "digits and '-'")
                               .arg(name));
    }
    for (const CompiledLibrary &l : compiledLibraries()) {
        if (l.name == name) {
            return failure(QStringLiteral("a library named '%1' is registered already").arg(name));
        }
    }
    if (name == QLatin1StringView("project") || name == QLatin1StringView("user"))
        return failure(QStringLiteral("'%1' is the name of a library on disk").arg(name));
    QString path = root;
    if (path.startsWith(QLatin1StringView("qrc:/")))
        path = path.mid(3);
    while (path.size() > 2 && path.endsWith(u'/'))
        path.chop(1);
    if (!path.startsWith(QLatin1StringView(":/"))) {
        return failure(QStringLiteral("'%1' isn't a resource path (\":/...\"): only libraries "
                                      "compiled into the application need no trust; a "
                                      "directory on disk is the project or user library")
                               .arg(root));
    }
    if (!QDir(path).exists())
        return failure(QStringLiteral("there is no resource directory %1").arg(path));
    applicationLibraries().append({ name, path });
    return { };
}

QUrl LibraryFile::url() const
{
    if (!compiled.isEmpty())
        return QUrl{ QStringLiteral("qrc") + path };
    return QUrl::fromLocalFile(path);
}

std::optional<LibraryFile> readCompiledFile(const CompiledLibrary &library, const QString &name,
                                            bool component)
{
    LibraryFile f;
    f.name = name;
    f.component = component;
    f.compiled = library.name;
    f.path = component ? QStringLiteral("%1/components/%2.qml").arg(library.root, name)
                       : QStringLiteral("%1/%2.qml").arg(library.root, name);
    QFile file(f.path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    f.data = file.readAll();
    if (!component)
        f.header = parseHeader(QString::fromUtf8(f.data), &f.headerError);
    return f; // compiled in: trusted like the application's code
}

std::optional<LibraryFile> findTemplate(const Locations &where, const QString &name)
{
    for (const Library library : { Library::Project, Library::User }) {
        const QString dir = where.directory(library);
        if (!dir.isEmpty() && QFileInfo::exists(filePath(dir, name, false)))
            return readLibraryFile(where, name, library, false);
    }
    for (const CompiledLibrary &library : compiledLibraries()) {
        if (auto f = readCompiledFile(library, name, false))
            return f;
    }
    return std::nullopt;
}

// --- TrustStore -------------------------------------------------------------

Locations locate()
{
    return Trust::locate(
            { { QCoreApplication::applicationDirPath(), QStringLiteral("above the executable") },
              { QDir::currentPath(), QStringLiteral("above the working directory") } });
}

QList<Trust::TrustedFile> trusted(const QList<TrustFile> &files)
{
    QList<Trust::TrustedFile> out;
    for (const TrustFile &f : files)
        out.append({ f.name, f.path, f.sha256 });
    return out;
}

// --- LibraryGuard -----------------------------------------------------------

void LibraryGuard::begin(const Locations &where)
{
    const QMutexLocker lock(&m_mutex);
    m_active = true;
    m_where = where;
    m_where.project = where.project.isEmpty() ? QString() : canonicalOrClean(where.project);
    m_where.user = canonicalOrClean(where.user);
    m_allowed.clear();
    m_untrusted.clear();
}

void LibraryGuard::allow(const QString &path)
{
    const QMutexLocker lock(&m_mutex);
    m_allowed = canonicalOrClean(path);
}

void LibraryGuard::end()
{
    const QMutexLocker lock(&m_mutex);
    m_active = false;
}

QList<TrustFile> LibraryGuard::untrusted() const
{
    const QMutexLocker lock(&m_mutex);
    return m_untrusted;
}

bool LibraryGuard::check(const QString &path, bool record)
{
    Locations where;
    QString allowed;
    {
        const QMutexLocker lock(&m_mutex);
        if (!m_active)
            return true;
        where = m_where;
        allowed = m_allowed;
    }
    const QFileInfo info(path);
    if (!info.isFile())
        return true;
    const QString canonical = Instance::canonicalPath(info.filePath());
    if (!allowed.isEmpty() && canonical == allowed)
        return true;
    const std::optional<std::pair<QString, QString>> in = namedIn(info, canonical, where);
    if (!in)
        return true;
    const auto &[library, named] = *in;
    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly))
        return true; // the engine will report it can't read it
    const QByteArray data = file.readAll();
    TrustFile f;
    f.path = canonical;
    f.sha256 = sha256(data);
    f.reason = TrustStore(where.trustFile).untrustedReason(canonical, f.sha256, where.scopeKey());
    if (f.reason.isEmpty())
        return true;
    f.name = QDir(library).relativeFilePath(named);
    if (!f.name.contains(QLatin1Char('/')) && f.name.endsWith(QLatin1StringView(".qml")))
        f.name.chop(4);
    f.source = QString::fromUtf8(data);
    if (!record)
        return false;
    const QMutexLocker lock(&m_mutex);
    const bool recorded = std::any_of(m_untrusted.cbegin(), m_untrusted.cend(),
                                      [&](const TrustFile &u) { return u.path == f.path; });
    if (!recorded)
        m_untrusted << f;
    return false;
}

QUrl LibraryGuard::intercept(const QUrl &path, DataType type)
{
    if (type == UrlString || !path.isLocalFile())
        return path;
    const QString file = path.toLocalFile();
    if (check(file))
        return path;
    // A local file that doesn't exist: fails at once, where an unknown scheme
    // might be tried over the network, asynchronously.
    return QUrl::fromLocalFile(file + QStringLiteral(".untrusted-by-sonde"));
}

LibraryFile readLibraryFile(const Locations &where, const QString &name, Library library,
                            bool component)
{
    LibraryFile f;
    f.name = name;
    f.library = library;
    f.component = component;
    f.path = filePath(where.directory(library), name, component);
    QFile file(f.path);
    if (file.open(QIODevice::ReadOnly))
        f.data = file.readAll();
    if (!component) {
        f.header = parseHeader(QString::fromUtf8(f.data), &f.headerError);
    }
    const QString canonical = Instance::canonicalPath(f.path);
    f.untrusted = TrustStore(where.trustFile)
                          .untrustedReason(canonical, sha256(f.data), where.scopeKey());
    return f;
}

bool checkName(const QString &name, bool component, QString *error)
{
    if (component ? isComponentName(name) : isTemplateName(name))
        return true;
    *error = component
            ? QStringLiteral("'%1' can't be a component's name: use a QML type name, a capital "
                             "letter then letters, digits or _ (at most 64), e.g. 'Plot'; or "
                             "values/<value type> for a value visualiser, e.g. 'values/QColor'")
                      .arg(name)
            : QStringLiteral("'%1' can't be a template's name: use lower-case letters, digits "
                             "and '-' (at most 64), e.g. 'frame-times'")
                      .arg(name);
    return false;
}

namespace {

/// @brief The note naming what @p files import from outside the libraries, or empty.
QString outsideImportsNote(const QList<TrustFile> &files, const Locations &where)
{
    QStringList outside;
    for (const TrustFile &f : files) {
        for (const QString &p :
             Trust::outsideImports(f.path, f.source.toUtf8(), { where.project, where.user })) {
            if (!outside.contains(p))
                outside << p;
        }
    }
    if (outside.isEmpty())
        return { };
    return QStringLiteral("They import from outside the libraries, which trust doesn't "
                          "check: whatever is there when the template opens runs too "
                          "(design 0092):\n- ")
            + outside.join(QStringLiteral("\n- ")) + u'\n';
}

} // namespace

QString untrustedReply(const QString &templateName, const QList<TrustFile> &files,
                       const Locations &where)
{
    QString text = QStringLiteral("Template '%1' can't open: these files aren't trusted here "
                                  "(design 0023):\n")
                           .arg(templateName);
    QStringList project;
    QStringList user;
    const QString userDir = Instance::canonicalPath(where.user);
    for (const TrustFile &f : files) {
        text += QStringLiteral("- %1: %2\n").arg(f.path, f.reason);
        (!userDir.isEmpty() && f.path.startsWith(userDir + u'/') ? user : project) << f.name;
    }
    text += outsideImportsNote(files, where);
    text += QStringLiteral("Trusting them is the user's decision: ask them to read the files, "
                           "then to run");
    if (!project.isEmpty())
        text += QStringLiteral("\n  sonde trust ") + project.join(u' ');
    if (!user.isEmpty())
        text += QStringLiteral("\n  sonde trust --user ") + user.join(u' ');
    return text
            + QStringLiteral("\nThen open it again. Files it imports that aren't trusted either "
                             "are named then.");
}

} // namespace QmlTemplates

} // namespace Sonde
