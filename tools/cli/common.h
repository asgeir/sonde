#pragma once

/// @file common.h
/// @brief What the `sonde` command's parts share: stopping with a status, printing, and
///        JSON values written as the Python `sonde` wrote them (design 0030).

#include <QtCore/QJsonValue>
#include <QtCore/QString>

#include <exception>
#include <optional>
#include <utility>

namespace Sonde::Cli {

/// @brief Thrown to stop the command: main() prints the message, if any, and exits with
///        the status.
struct Exit : std::exception
{
    /// @brief Stops with @p text (none if empty) and @p exitStatus.
    Exit(QString text, int exitStatus) : message(std::move(text)), status(exitStatus) { }

    QString message; ///< Printed after "sonde: " on stderr; nothing if empty.
    int status; ///< The exit status.
};

/// @brief What `sonde run`, and `sonde types`, say in a build without scripting: the command
///        isn't there, and why.
inline constexpr const char *kNoScripting =
        "this sonde was built without scripting (the CMake option SONDE_BUILD_SCRIPTING was "
        "OFF), so it has no 'run'; build it with the option ON to run repro scripts";

/// @brief Stops with "sonde: @p message" on stderr and exit status @p status (3, a
///        configuration error, unless said otherwise).
[[noreturn]] void fail(const QString &message, int status = 3);

/// @brief Stops with exit status @p status, printing nothing more.
[[noreturn]] void exitWith(int status);

/// @brief Writes @p text to stdout, in UTF-8.
void write(const QString &text);

/// @brief Writes @p text and a newline to stdout, as Python's print() does.
void print(const QString &text);

/// @brief Writes @p text and a newline to stderr.
void printError(const QString &text);

/// @brief @p path with the platform's separators, as Python's os.path functions give it.
QString nativePath(const QString &path);

/// @brief The local sockets a live process listens on, and the --local that reaches the
///        first, for a message that couldn't find the application (design 0136); empty if
///        there are none.
QString localSocketHint();

/// @brief Removes the directory @p path and what is in it. A link (or a Windows junction)
///        is removed itself, never what it points at: a cloned checkout can hold one.
void removeDirectory(const QString &path);

/// @brief @p value as Python's str() gives it for what json.load() returned.
QString pyStr(const QJsonValue &value);

/// @brief @p value as Python's repr() gives it for what json.load() returned. Objects come
///        with their keys sorted, as a Sonde server writes them.
QString pyRepr(const QJsonValue &value);

/// @brief @p value as Python's json.dumps() gives it (ASCII only, ", " and ": ").
QString pyJson(const QJsonValue &value);

/// @brief Any JSON value in @p data (an object, array, string, number, true, false or
///        null), or nothing with @p error set.
std::optional<QJsonValue> parseJson(const QByteArray &data, QString *error);

} // namespace Sonde::Cli
