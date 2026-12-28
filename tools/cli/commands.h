#pragma once

/// @file commands.h
/// @brief The catalogue of `sonde`'s commands: the one description from which `--help`, each
///        command's `-h` and parsing, the man pages and the shell completions all come (design
///        0036).

#include "arguments.h"

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Sonde::Cli {

/// @brief What a value or an argument completes to in the shell.
enum class Completion {
    None, ///< Nothing.
    Path, ///< A file or directory.
    Tool, ///< A tool of the running application.
    Resource, ///< A resource's URI, of the running application (design 0112).
    Template, ///< A template or component in the libraries.
    Container, ///< A running container, `auto`, or a docker ps filter.
    Choices, ///< One of a fixed list (CommandDoc::choices).
};

/// @brief One line of `--help` for a command: how it is called, and what it does.
struct FormDoc
{
    QString synopsis; ///< After "sonde ": "log [-n N]".
    QString summary; ///< What it does, in a few words; wrapped by --help.
};

/// @brief One of `sonde`'s commands.
struct CommandDoc
{
    QString name; ///< The word after "sonde": "trust"; "--version" for the option.
    QString group; ///< The --help group it is listed in; empty for the ungrouped ones.
    QList<FormDoc> forms; ///< Its lines in --help, in order.
    ArgumentSpec spec; ///< Its flags, options and arguments, for -h and parsing.
    Completion positional = Completion::None; ///< What its arguments complete to.
    QStringList choices; ///< With Completion::Choices: the choices.
    QHash<QString, Completion> optionCompletion; ///< What each value option completes to.
    QString details; ///< More for the man page, if any; paragraphs separated by blank lines.
};

/// @brief An option that comes before the command, such as --config.
struct GlobalOptionDoc
{
    QString name; ///< "--config".
    QString metavar; ///< "PATH".
    QString help; ///< What it does.
    Completion completion = Completion::None; ///< What its value completes to.
};

/// @brief A section of prose: in --help after the commands, and in the man page.
struct TopicDoc
{
    QString manSection; ///< The man page section it goes in: "FILES", "CONFIGURATION".
    QString text; ///< The text as --help prints it: lines, indented where it shows code.
};

/// @brief The commands, in the order --help lists them.
const QList<CommandDoc> &commands();
/// @brief The command called @p name, or nullptr.
const CommandDoc *command(const QString &name);
/// @brief The options before the command.
const QList<GlobalOptionDoc> &globalOptions();
/// @brief The commands that talk to an application: they read the options that say which
///        (--local, --url, --docker and the rest) after their name too (designs 0067, 0167).
///        A command added that talks to one goes here, and in the test that checks them.
const QStringList &endpointCommands();
/// @brief The prose sections, in order.
const QList<TopicDoc> &topics();
/// @brief The environment variables sonde reads or sets: name and what it is for.
const QList<std::pair<QString, QString>> &environment();
/// @brief A few examples for the man page: the command line, and what it does.
const QList<std::pair<QString, QString>> &examples();
/// @brief What `sonde --help` prints.
QString usageText();

} // namespace Sonde::Cli
