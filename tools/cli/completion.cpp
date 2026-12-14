/// @file completion.cpp
/// @brief Shell completion for `sonde` and `sonde-bridge` (design 0036).

#include "completion.h"

#include "bridge.h"
#include "commands.h"
#include "resources.h"
#include "common.h"

#include "trust_p.h"

#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>

namespace Sonde::Cli {

namespace {

/// @brief How long completion waits for the application or docker.
constexpr int kCompletionTimeoutMs = 1000;

/// @brief The global options that take a value.
QStringList globalValueOptions()
{
    QStringList names;
    for (const GlobalOptionDoc &o : globalOptions())
        names << o.name;
    return names;
}

/// @brief The commands a user types (not --version, which is an option).
QList<const CommandDoc *> typedCommands()
{
    QList<const CommandDoc *> out;
    for (const CommandDoc &c : commands()) {
        if (!c.name.startsWith(u'-'))
            out << &c;
    }
    return out;
}

/// @brief Every option of @p c, -h and --help included.
QStringList commandOptions(const CommandDoc &c)
{
    QStringList out{ QStringLiteral("-h"), QStringLiteral("--help") };
    for (const auto &flag : c.spec.flags)
        out << flag.first;
    for (const ValueOption &v : c.spec.values)
        out << v.name;
    return out;
}

/// @brief @p text inside single quotes, for a shell.
QString quoted(QString text)
{
    text.replace(u'\'', QStringLiteral("'\\''"));
    return u'\'' + text + u'\'';
}

// --- bash ---------------------------------------------------------------------------------

/// @brief The bash code that completes @p kind into COMPREPLY, then returns.
QString bashComplete(Completion kind, const CommandDoc *c)
{
    switch (kind) {
    case Completion::Path:
        return QStringLiteral(
                "compopt -o filenames 2>/dev/null; COMPREPLY=($(compgen -f -- \"$cur\")); return");
    case Completion::Tool:
        return QStringLiteral("_sonde_offer < <(command sonde \"${globals[@]}\" __complete tools "
                              "2>/dev/null); return");
    case Completion::Resource:
        // A URI has colons, which bash splits words at: the word is read from the line, and
        // what comes before its last colon is left out of each offer, as bash-completion's
        // __ltrim_colon_completions does.
        return QStringLiteral(
                "local word=${COMP_LINE:0:COMP_POINT} strip= name; word=${word##* }; [[ $word == "
                "*:* ]] && strip=${word%\"${word##*:}\"}; while IFS= read -r name; do [[ $name "
                "== \"$word\"* ]] && COMPREPLY+=(\"${name#\"$strip\"}\"); done < <(command sonde "
                "\"${globals[@]}\" __complete resources 2>/dev/null); return");
    case Completion::Template:
        return QStringLiteral("local user=; [[ \" ${COMP_WORDS[*]} \" == *\" --user \"* ]] && "
                              "user=--user; _sonde_offer < <(command sonde \"${globals[@]}\" "
                              "__complete templates $user 2>/dev/null); return");
    case Completion::Container:
        return QStringLiteral(
                "_sonde_offer < <(command sonde __complete containers 2>/dev/null); return");
    case Completion::Choices:
        return QStringLiteral("COMPREPLY=($(compgen -W %1 -- \"$cur\")); return")
                .arg(quoted(c ? c->choices.join(u' ') : QString()));
    case Completion::None:
        break;
    }
    return QStringLiteral("return");
}

/// @brief The bash script.
QString bashScript()
{
    QStringList words;
    for (const CommandDoc *c : typedCommands())
        words << c->name;
    words << globalValueOptions() << QStringLiteral("--version") << QStringLiteral("--help");

    QString out =
            QStringLiteral(
                    "# bash completion for sonde and sonde-bridge, written by `sonde completion "
                    "bash`\n"
                    "# (design 0036). Load it with: eval \"$(sonde completion bash)\"\n\n"
                    "# Offers the lines read that start with $cur. Names from the application "
                    "or the\n"
                    "# checkout never go through compgen -W, which would expand them.\n"
                    "_sonde_offer() {\n"
                    "    local name\n"
                    "    while IFS= read -r name; do\n"
                    "        [[ $name == \"$cur\"* ]] && COMPREPLY+=(\"$name\")\n"
                    "    done\n"
                    "}\n\n"
                    "_sonde() {\n"
                    "    local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD-1]}\n"
                    "    local i=1 command= globals=()\n"
                    "    while (( i < COMP_CWORD )); do\n"
                    "        case ${COMP_WORDS[i]} in\n"
                    "            %1) globals+=(\"${COMP_WORDS[i]}\" \"${COMP_WORDS[i+1]}\"); (( i "
                    "+= 2 )) ;;\n"
                    "            *) command=${COMP_WORDS[i]}; break ;;\n"
                    "        esac\n"
                    "    done\n"
                    "    COMPREPLY=()\n"
                    "    if [[ -z $command ]]; then\n"
                    "        case $prev in\n")
                    .arg(globalValueOptions().join(u'|'));
    for (const GlobalOptionDoc &o : globalOptions()) {
        out += QStringLiteral("            %1) %2 ;;\n")
                       .arg(o.name, bashComplete(o.completion, nullptr));
    }
    out += QStringLiteral("        esac\n"
                          "        COMPREPLY=($(compgen -W %1 -- \"$cur\"))\n"
                          "        # A word that isn't an option may be a tool's name.\n"
                          "        if [[ -n $cur && $cur != -* ]]; then\n"
                          "            _sonde_offer < <(command sonde \"${globals[@]}\" __complete "
                          "tools 2>/dev/null)\n"
                          "        fi\n"
                          "        return\n"
                          "    fi\n"
                          "    case $command in\n")
                   .arg(quoted(words.join(u' ')));
    for (const CommandDoc *c : typedCommands()) {
        out += QStringLiteral("        %1)\n").arg(c->name);
        if (!c->spec.values.isEmpty()) {
            out += QStringLiteral("            case $prev in\n");
            for (const ValueOption &v : c->spec.values) {
                out += QStringLiteral("                %1) %2 ;;\n")
                               .arg(v.name, bashComplete(c->optionCompletion.value(v.name), c));
            }
            out += QStringLiteral("            esac\n");
        }
        out += QStringLiteral("            [[ $cur == -* ]] && { COMPREPLY=($(compgen -W %1 -- "
                              "\"$cur\")); return; }\n")
                       .arg(quoted(commandOptions(*c).join(u' ')));
        out += QStringLiteral("            %1 ;;\n").arg(bashComplete(c->positional, c));
    }
    out += QStringLiteral("    esac\n}\n\n");

    QStringList bridgeOptions{ QStringLiteral("-h"), QStringLiteral("--help") };
    QStringList bridgeValues;
    for (const Bridge::OptionDoc &o : Bridge::commandLineOptions()) {
        bridgeOptions << QStringLiteral("--") + o.name;
        if (!o.valueName.isEmpty())
            bridgeValues << QStringLiteral("--") + o.name;
    }
    out += QStringLiteral(
                   "_sonde_bridge() {\n"
                   "    local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD-1]}\n"
                   "    COMPREPLY=()\n"
                   "    case $prev in %1) return ;; esac\n"
                   "    [[ $cur == -* ]] && COMPREPLY=($(compgen -W %2 -- \"$cur\"))\n"
                   "}\n\n"
                   "complete -F _sonde sonde\n"
                   "complete -F _sonde_bridge sonde-bridge\n")
                   .arg(bridgeValues.join(u'|'), quoted(bridgeOptions.join(u' ')));
    return out;
}

// --- zsh ----------------------------------------------------------------------------------

/// @brief The zsh code that completes @p kind, then returns.
QString zshComplete(Completion kind, const CommandDoc *c)
{
    switch (kind) {
    case Completion::Path:
        return QStringLiteral("_files; return");
    case Completion::Tool:
        return QStringLiteral("compadd -- ${(f)\"$(command sonde $globals __complete tools "
                              "2>/dev/null)\"}; return");
    case Completion::Resource:
        return QStringLiteral("compadd -- ${(f)\"$(command sonde $globals __complete resources "
                              "2>/dev/null)\"}; return");
    case Completion::Template:
        return QStringLiteral("local user=; (( ${words[(I)--user]} )) && user=--user; compadd -- "
                              "${(f)\"$(command sonde $globals __complete templates $user "
                              "2>/dev/null)\"}; return");
    case Completion::Container:
        return QStringLiteral("compadd -- ${(f)\"$(command sonde __complete containers "
                              "2>/dev/null)\"}; return");
    case Completion::Choices:
        return QStringLiteral("compadd -- %1; return").arg(c ? c->choices.join(u' ') : QString());
    case Completion::None:
        break;
    }
    return QStringLiteral("return");
}

/// @brief @p text cut to a short description for zsh's menu.
QString shortSummary(const QString &text)
{
    constexpr qsizetype kMost = 60;
    QString s = text.section(QStringLiteral("; "), 0, 0);
    if (s.size() > kMost)
        s = s.left(kMost - 3) + QStringLiteral("...");
    return s.replace(u':', QStringLiteral("\\:"));
}

/// @brief The zsh script.
QString zshScript()
{
    QString out = QStringLiteral(
            "#compdef sonde sonde-bridge\n"
            "# zsh completion for sonde and sonde-bridge, written by `sonde completion zsh`\n"
            "# (design 0036). Load it with: eval \"$(sonde completion zsh)\", after compinit.\n\n"
            "_sonde_bridge() {\n"
            "    _arguments \\\n"
            "        '(-h --help)'{-h,--help}'[show the options]' \\\n");
    for (const Bridge::OptionDoc &o : Bridge::commandLineOptions()) {
        out += QStringLiteral("        %1 \\\n")
                       .arg(quoted(
                               QStringLiteral("--%1[%2]%3")
                                       .arg(o.name, shortSummary(o.description).replace(u']', u')'),
                                            o.valueName.isEmpty()
                                                    ? QString()
                                                    : QStringLiteral(":%1:").arg(o.valueName))));
    }
    out += QStringLiteral("        ':local server name or socket path:'\n}\n\n");

    out += QStringLiteral("_sonde() {\n"
                          "    if [[ $service == sonde-bridge ]]; then _sonde_bridge; return; fi\n"
                          "    local -a globals\n"
                          "    local i=2 command=\n"
                          "    while (( i < CURRENT )); do\n"
                          "        case $words[i] in\n"
                          "            %1) globals+=($words[i] $words[i+1]); (( i += 2 )) ;;\n"
                          "            *) command=$words[i]; break ;;\n"
                          "        esac\n"
                          "    done\n"
                          "    local cur=$words[CURRENT] prev=$words[CURRENT-1]\n"
                          "    if [[ -z $command ]]; then\n"
                          "        case $prev in\n")
                   .arg(globalValueOptions().join(u'|'));
    for (const GlobalOptionDoc &o : globalOptions()) {
        out += QStringLiteral("            %1) %2 ;;\n")
                       .arg(o.name, zshComplete(o.completion, nullptr));
    }
    out += QStringLiteral("        esac\n        local -a cmds\n        cmds=(\n");
    for (const CommandDoc *c : typedCommands()) {
        out += QStringLiteral("            %1\n")
                       .arg(quoted(c->name + u':' + shortSummary(c->forms.value(0).summary)));
    }
    out += QStringLiteral("        )\n"
                          "        if [[ $cur == -* ]]; then\n"
                          "            compadd -- %1 --version --help\n"
                          "        else\n"
                          "            _describe -t commands 'sonde command' cmds\n"
                          "            # A word that isn't an option may be a tool's name.\n"
                          "            [[ -n $cur ]] && compadd -- ${(f)\"$(command sonde "
                          "$globals __complete tools 2>/dev/null)\"}\n"
                          "        fi\n"
                          "        return\n"
                          "    fi\n"
                          "    case $command in\n")
                   .arg(globalValueOptions().join(u' '));
    for (const CommandDoc *c : typedCommands()) {
        out += QStringLiteral("        %1)\n").arg(c->name);
        if (!c->spec.values.isEmpty()) {
            out += QStringLiteral("            case $prev in\n");
            for (const ValueOption &v : c->spec.values) {
                out += QStringLiteral("                %1) %2 ;;\n")
                               .arg(v.name, zshComplete(c->optionCompletion.value(v.name), c));
            }
            out += QStringLiteral("            esac\n");
        }
        out += QStringLiteral("            [[ $cur == -* ]] && { compadd -- %1; return; }\n")
                       .arg(commandOptions(*c).join(u' '));
        out += QStringLiteral("            %1 ;;\n").arg(zshComplete(c->positional, c));
    }
    out += QStringLiteral(
            "    esac\n"
            "}\n\n"
            "# Autoloaded from fpath, run it; sourced, register it.\n"
            "if [[ $funcstack[1] == _sonde ]]; then _sonde \"$@\"; else compdef _sonde sonde "
            "sonde-bridge; fi\n");
    return out;
}

// --- __complete ---------------------------------------------------------------------------

/// @brief The running application's tool names, or nothing.
QStringList toolNames(const Options &options)
{
    try {
        Client client = clientFrom(options);
        client.setTimeoutMs(kCompletionTimeoutMs);
        QStringList names;
        const QJsonObject result = client.request(QStringLiteral("tools/list"), { });
        for (const auto &t : result.value(QStringLiteral("tools")).toArray())
            names << t.toObject().value(QStringLiteral("name")).toString();
        return names;
    } catch (const Exit &) {
        return { }; // nothing listening, too slow, or refused: nothing to offer
    }
}

/// @brief The URIs of the running application's resources; none if nothing answers quickly.
QStringList resourceUris(const Options &options)
{
    try {
        Client client = clientFrom(options);
        client.setTimeoutMs(kCompletionTimeoutMs);
        return Sonde::Cli::resourceUris(client);
    } catch (const Exit &) {
        return { }; // nothing listening, too slow, or refused: nothing to offer
    }
}

/// @brief The template and component names in the project library, or the user's.
QStringList templateNames(bool user)
{
    const Trust::Locations where = Trust::locate(
            { { QDir::currentPath(), QStringLiteral("above the working directory") } });
    const QString library = user ? where.user : where.project;
    if (library.isEmpty())
        return { };
    QStringList names;
    for (const QString &f : QDir(library).entryList({ QStringLiteral("*.qml") }, QDir::Files))
        names << f.chopped(4);
    const QDir components(library + QStringLiteral("/components"));
    for (const QString &f : components.entryList({ QStringLiteral("*.qml") }, QDir::Files))
        names << f.chopped(4);
    return names;
}

/// @brief Running containers' names, and what else --docker takes.
QStringList containerNames()
{
    QStringList names{ QStringLiteral("auto"), QStringLiteral("label="),
                       QStringLiteral("ancestor=") };
    const QString docker = QStandardPaths::findExecutable(QStringLiteral("docker"));
    if (docker.isEmpty())
        return names;
    QProcess ps;
    ps.start(docker,
             { QStringLiteral("ps"), QStringLiteral("--format"), QStringLiteral("{{.Names}}") });
    if (!ps.waitForFinished(kCompletionTimeoutMs)) {
        ps.kill();
        ps.waitForFinished(100);
        return names;
    }
    names << QString::fromLocal8Bit(ps.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
    return names;
}

} // namespace

std::optional<QString> completionScript(const QString &shell)
{
    if (shell == QLatin1StringView("bash"))
        return bashScript();
    if (shell == QLatin1StringView("zsh"))
        return zshScript();
    return std::nullopt;
}

void completionCommand(const QStringList &args)
{
    const ArgumentSpec &spec = command(QStringLiteral("completion"))->spec;
    const QString shell = parseArguments(spec, args).positionals.value(0);
    const auto script = completionScript(shell);
    if (!script) {
        usageError(spec,
                   shell.isEmpty() ? QStringLiteral("the shell is required: bash or zsh")
                                   : QStringLiteral("argument shell: invalid choice: '%1' "
                                                    "(choose from 'bash', 'zsh')")
                                             .arg(shell));
    }
    write(*script);
}

void completeCommand(const Options &options, const QStringList &args)
{
    const QString what = args.value(0);
    QStringList names;
    if (what == QLatin1StringView("tools")) {
        names = toolNames(options);
    } else if (what == QLatin1StringView("resources")) {
        // URIs have more than names do, but nothing a shell would run (design 0112).
        static const QRegularExpression uri(QStringLiteral("^[A-Za-z0-9_.:=@+/%~-]+$"));
        QStringList uris = resourceUris(options);
        uris.removeIf([](const QString &u) { return !uri.match(u).hasMatch(); });
        if (!uris.isEmpty())
            print(uris.join(u'\n'));
        return;
    } else if (what == QLatin1StringView("templates")) {
        names = templateNames(args.contains(QStringLiteral("--user")));
    } else if (what == QLatin1StringView("containers")) {
        names = containerNames();
    }
    // Only plain names: one from a cloned checkout or an unknown server can hold anything.
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_.:=@+-]+$"));
    names.removeIf([](const QString &name) { return !plain.match(name).hasMatch(); });
    if (!names.isEmpty())
        print(names.join(u'\n'));
}

} // namespace Sonde::Cli
