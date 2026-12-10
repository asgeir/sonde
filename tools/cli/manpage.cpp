/// @file manpage.cpp
/// @brief The man pages of `sonde`, `sonde-bridge` and `sonde-viewer` (design 0036).

#include "manpage.h"

#include "bridge.h"
#include "commands.h"

#include <sonde/version.h>

#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

namespace Sonde::Cli {

namespace {

/// @brief @p text with roff's special characters escaped: a backslash, a hyphen (so options
///        copy as typed), and a period or quote at the start of a line.
QString roff(const QString &text)
{
    QString out = text;
    out.replace(u'\\', QStringLiteral("\\e"));
    out.replace(u'-', QStringLiteral("\\-"));
    QStringList lines = out.split(u'\n');
    for (QString &line : lines) {
        if (line.startsWith(u'.') || line.startsWith(u'\''))
            line.prepend(QStringLiteral("\\&"));
    }
    return lines.join(u'\n');
}

/// @brief @p text as filled roff text: its words in lines of at most 78 characters (roff
///        fills them again), escaped.
QString filled(const QString &text)
{
    constexpr qsizetype kWidth = 78;
    QStringList lines;
    QString line;
    for (const QString &word : text.simplified().split(u' ', Qt::SkipEmptyParts)) {
        if (!line.isEmpty() && line.size() + 1 + word.size() > kWidth) {
            lines << line;
            line.clear();
        }
        line += line.isEmpty() ? word : u' ' + word;
    }
    if (!line.isEmpty())
        lines << line;
    return roff(lines.join(u'\n'));
}

/// @brief @p text in bold.
QString bold(const QString &text)
{
    return QStringLiteral("\\fB") + roff(text) + QStringLiteral("\\fR");
}

/// @brief Prose as roff paragraphs: a paragraph of lines indented by spaces (an example, a
///        table) is kept as it is; the others are filled.
QString prose(const QString &text)
{
    QString out;
    for (const QString &paragraph : text.split(QStringLiteral("\n\n"), Qt::SkipEmptyParts)) {
        const QStringList lines = paragraph.split(u'\n');
        const bool literal = std::any_of(lines.cbegin(), lines.cend(), [](const QString &l) {
            return l.startsWith(QStringLiteral("  "));
        });
        if (literal) {
            out += QStringLiteral(".PP\n.nf\n") + roff(paragraph) + QStringLiteral("\n.fi\n");
        } else {
            out += QStringLiteral(".PP\n") + filled(paragraph) + u'\n';
        }
    }
    return out;
}

/// @brief The top of a page.
QString header(const QString &program)
{
    return QStringLiteral(".TH %1 1 \"\" \"Sonde %2\" \"User Commands\"\n")
            .arg(program.toUpper().replace(u'-', QStringLiteral("\\-")),
                 QStringLiteral(SONDE_VERSION_STR));
}

/// @brief A command's options, as an indented list.
QString options(const CommandDoc &c)
{
    QString out;
    const auto item = [&out](const QString &name, const QString &help) {
        out += QStringLiteral(".TP\n") + bold(name) + u'\n'
                + (help.isEmpty() ? QStringLiteral("\\&") : filled(help)) + u'\n';
    };
    if (!c.spec.positional.isEmpty())
        item(c.spec.positional.toUpper(), c.spec.positionalHelp);
    for (const auto &[flag, help] : c.spec.flags)
        item(flag, help);
    for (const ValueOption &v : c.spec.values)
        item(v.name + u' ' + v.metavar, v.help);
    return out.isEmpty() ? QString() : QStringLiteral(".RS\n") + out + QStringLiteral(".RE\n");
}

/// @brief sonde's man page.
QString sondePage()
{
    QString out = header(QStringLiteral("sonde"));
    out += QStringLiteral(".SH NAME\nsonde \\- drive a Qt application with Sonde in it, for an "
                          "AI agent\n");
    out += QStringLiteral(".SH SYNOPSIS\n.B sonde\n[\\fIoptions\\fR] \\fIcommand\\fR "
                          "[\\fIarguments\\fR]\n.br\n.B sonde\n[\\fIoptions\\fR] "
                          "\\fItool_name\\fR ['\\fIJSON\\fR']\n");
    out += QStringLiteral(".SH DESCRIPTION\n")
            + prose(QStringLiteral(
                    "sonde builds, starts and restarts an application that has Sonde, the "
                    "Model Context Protocol server for Qt, in it; connects MCP clients to it "
                    "through sonde-bridge; and calls its tools from the command line. It is "
                    "meant for AI agents as much as for people, so its output is short.\n\n"
                    "A project is the directory with .sonde/config.json, found from the "
                    "working directory up. A tool's name has an underscore, so any word with "
                    "one is a tool to call. Another word NAME runs sonde-NAME from PATH, as "
                    "git does."));
    out += QStringLiteral(".SH COMMANDS\n");
    QString group = QStringLiteral("(none)");
    for (const CommandDoc &c : commands()) {
        if (c.group != group) {
            group = c.group;
            out += QStringLiteral(".SS \"%1\"\n")
                           .arg(group.isEmpty() ? QStringLiteral("Other") : roff(group));
        }
        for (const FormDoc &form : c.forms) {
            out += QStringLiteral(".TP\n") + bold(QStringLiteral("sonde ") + form.synopsis) + u'\n'
                    + (form.summary.isEmpty() ? QStringLiteral("\\&") : filled(form.summary))
                    + u'\n';
        }
        if (!c.details.isEmpty())
            out += QStringLiteral(".IP\n") + filled(c.details) + u'\n';
        out += options(c);
    }
    out += QStringLiteral(".SH OPTIONS\nThese come before the command.\n");
    for (const GlobalOptionDoc &o : globalOptions()) {
        out += QStringLiteral(".TP\n") + bold(o.name + u' ' + o.metavar) + u'\n' + filled(o.help)
                + u'\n';
    }
    for (const TopicDoc &t : topics())
        out += QStringLiteral(".SH \"%1\"\n").arg(t.manSection) + prose(t.text);
    out += QStringLiteral(".SH ENVIRONMENT\n");
    for (const auto &[name, what] : environment())
        out += QStringLiteral(".TP\n") + bold(name) + u'\n' + filled(what) + u'\n';
    out += QStringLiteral(".SH EXAMPLES\n");
    for (const auto &[line, what] : examples())
        out += QStringLiteral(".TP\n") + bold(line) + u'\n' + filled(what) + u'\n';
    out += QStringLiteral(".SH \"SEE ALSO\"\n.BR sonde\\-bridge (1)\n.PP\n"
                          "The guides: https://asgeir.github.io/sonde/\n");
    return out;
}

/// @brief sonde-bridge's man page.
QString bridgePage()
{
    QString out = header(QStringLiteral("sonde-bridge"));
    // A man page's NAME line is lower case, without a full stop.
    QString what = Bridge::commandLineDescription();
    what.replace(0, 1, what.left(1).toLower());
    if (what.endsWith(u'.'))
        what.chop(1);
    out += QStringLiteral(".SH NAME\nsonde\\-bridge \\- ") + roff(what) + u'\n';
    const auto [argument, argumentHelp] = Bridge::commandLineArgument();
    out += QStringLiteral(".SH SYNOPSIS\n.B sonde\\-bridge\n[\\fIoptions\\fR] \\fI%1\\fR\n")
                   .arg(roff(argument));
    out += QStringLiteral(".SH DESCRIPTION\n")
            + prose(QStringLiteral(
                    "An MCP client starts sonde-bridge as a stdio server: it passes the client's "
                    "messages to a Sonde server's local socket, and the answers back. With "
                    "--reconnect it keeps running while the application restarts, holding "
                    "requests until it is back, so the client never sees it go.\n\n"
                    "sonde bridge runs it on the current checkout's socket, and sonde bridge "
                    "--docker inside a container."));
    out += QStringLiteral(".SH OPTIONS\n.TP\n") + bold(QStringLiteral("-h, --help")) + u'\n'
            + roff(QStringLiteral("Show the options.")) + u'\n';
    for (const Bridge::OptionDoc &o : Bridge::commandLineOptions()) {
        const QString name = QStringLiteral("--") + o.name
                + (o.valueName.isEmpty() ? QString() : u' ' + o.valueName.toUpper());
        out += QStringLiteral(".TP\n") + bold(name) + u'\n' + filled(o.description) + u'\n';
    }
    out += QStringLiteral(".SH ARGUMENTS\n.TP\n") + bold(argument.toUpper()) + u'\n'
            + roff(argumentHelp) + u'\n';
    out += QStringLiteral(".SH EXAMPLES\n.TP\n")
            + bold(QStringLiteral("claude mcp add myapp -- sonde-bridge --reconnect myapp-mcp"))
            + u'\n'
            + filled(QStringLiteral("Connect Claude Code to an application listening on the local "
                                    "socket myapp-mcp, through restarts."))
            + u'\n';
    out += QStringLiteral(".SH \"SEE ALSO\"\n.BR sonde (1)\n.PP\n"
                          "The guides: https://asgeir.github.io/sonde/\n");
    return out;
}

/// @brief sonde-viewer's man page: `sonde view`'s program (design 0071).
QString viewerPage()
{
    const CommandDoc *view = command(QStringLiteral("view"));
    QString out = header(QStringLiteral("sonde-viewer"));
    out += QStringLiteral(".SH NAME\nsonde\\-viewer \\- the program sonde view runs: a sonde "
                          "bridge that can draw windows\n");
    out += QStringLiteral(".SH SYNOPSIS\n.B sonde\\-viewer\n[\\fIoptions\\fR]\n");
    out += QStringLiteral(".SH DESCRIPTION\n")
            + prose(QStringLiteral("Run it as sonde view, which finds it beside sonde or on PATH "
                                   "and passes "
                                   "it its arguments: an MCP client starts it as a stdio server, "
                                   "as it would "
                                   "sonde-bridge.\n\n")
                    + (view ? view->details : QString()));
    out += QStringLiteral(".SH OPTIONS\n");
    if (view)
        out += options(*view);
    out += QStringLiteral(".SH EXAMPLES\n.TP\n")
            + bold(QStringLiteral("claude mcp add myapp -- sonde view")) + u'\n'
            + filled(QStringLiteral("Connect Claude Code to the project's application, with "
                                    "windows of its own over the application's objects."))
            + u'\n';
    out += QStringLiteral(".SH \"SEE ALSO\"\n.BR sonde (1),\n.BR sonde\\-bridge (1)\n.PP\n"
                          "The guides: https://asgeir.github.io/sonde/\n");
    return out;
}

} // namespace

namespace {

/// @brief @p page without a paragraph macro straight after a section heading, which starts
///        a paragraph anyway.
QString tidy(QString page)
{
    static const QRegularExpression redundant(QStringLiteral("(\\.S[HS] [^\\n]*\\n)\\.PP\\n"));
    return page.replace(redundant, QStringLiteral("\\1"));
}

} // namespace

std::optional<QString> manPage(const QString &program)
{
    if (program == QLatin1StringView("sonde"))
        return tidy(sondePage());
    if (program == QLatin1StringView("sonde-bridge"))
        return tidy(bridgePage());
    if (program == QLatin1StringView("sonde-viewer"))
        return tidy(viewerPage());
    return std::nullopt;
}

} // namespace Sonde::Cli
