#pragma once

/// @file crashreport_p.h
/// @brief Private, header-only and QtCore only: reading the record a fatal signal left
///        beside a local socket, and saying what became of the application (design 0139).
///        The bridge, `sonde` and Sonde's core share it.

#include "crashunwind_p.h"
#include "localname_p.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimeZone>

#include <csignal>
#include <optional>

namespace Sonde::CrashReport {

/// @brief The first line of a record, with its format's version.
inline constexpr const char *kHeader = "sonde-crash 1";
/// @brief How many of the crashed thread's frames a message shows.
inline constexpr int kFramesShown = 5;

/// @brief Where the record beside the local socket at @p socketPath is: empty on Windows.
inline QString path(const QString &socketPath)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(socketPath);
    return { };
#else
    return socketPath + QStringLiteral(".crash");
#endif
}

/// @brief The path of the local socket a name or path @p name stands for, as Qt makes it.
inline QString socketPathOf(const QString &name)
{
    return QDir::isAbsolutePath(name) ? name : QDir::tempPath() + u'/' + name;
}

/// @brief A module a crashed process had loaded.
struct Module
{
    QString path; ///< Its file.
    quint64 base = 0; ///< Where it was loaded: its first mapping, or its Mach-O header.
};

/// @brief What a record says.
struct Report
{
    qint64 pid = -1; ///< The process that crashed.
    int signal = 0; ///< The signal that stopped it.
    QDateTime time; ///< When, to the second.
    QList<quint64> frames; ///< The crashed thread's frames, innermost first.
    int linkRegister = -1; ///< The index in frames of the one from the link register, or -1:
    ///< the caller only if the crash was in a function that calls none.
    quint64 at = 0; ///< Where it crashed, if the record says so apart from the frames.
    bool gaveUp = false; ///< Whether the frames end before the thread's outermost one.
    QString missing; ///< A file whose unwind tables were needed and couldn't be had, or empty.
    bool complete = false; ///< Whether the record was written to its end (design 0147).
    bool unwound = false; ///< Whether frames were unwound from the record's stack just now.
    QList<Module> modules; ///< What it had loaded.
    QList<int> frameModules; ///< The index in modules of each frame's module, or -1.
};

/// @brief The usual name of signal @p sig: "SIGSEGV".
inline QString signalName(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return QStringLiteral("SIGSEGV, a bad memory access");
#if defined(SIGBUS) // not on Windows
    case SIGBUS:
        return QStringLiteral("SIGBUS, a bad memory access");
#endif
    case SIGILL:
        return QStringLiteral("SIGILL, an illegal instruction");
    case SIGFPE:
        return QStringLiteral("SIGFPE, an arithmetic error");
    case SIGABRT:
        return QStringLiteral("SIGABRT, abort() was called, as by a failed assertion");
    default:
        return QStringLiteral("signal %1").arg(sig);
    }
}

namespace Detail {

/// @brief One line of /proc/PID/maps, if it maps a file, or code that is in none.
inline std::optional<Mapping> parseMapping(const QString &line)
{
    const QStringList parts = line.split(u' ', Qt::SkipEmptyParts);
    const bool ofFile = parts.size() >= 6 && parts.at(5).startsWith(u'/');
    if (!ofFile && (parts.size() < 5 || !parts.at(1).contains(u'x')))
        return std::nullopt;
    const QStringList range = parts.at(0).split(u'-');
    if (range.size() != 2)
        return std::nullopt;
    Mapping m;
    m.start = range.at(0).toULongLong(nullptr, 16);
    m.end = range.at(1).toULongLong(nullptr, 16);
    m.offset = parts.at(2).toULongLong(nullptr, 16);
    m.inode = parts.at(4).toULongLong();
    m.executable = parts.at(1).contains(u'x');
    // A path may have spaces: the rest of the line.
    if (ofFile)
        m.path = parts.mid(5).join(u' ');
    return m;
}

} // namespace Detail

namespace Detail {

/// @brief The index in @p modules of the Linux module mapped at @p pc in @p maps, adding it
///        if needed; -1 if no file is mapped there. A module is loaded where its offset 0 is,
///        the nearest at or below: the file may be mapped again elsewhere, to be read.
inline int linuxModule(quint64 pc, const QList<Mapping> &maps, QList<Module> &modules)
{
    for (const Mapping &m : maps) {
        if (pc < m.start || pc >= m.end)
            continue;
        if (m.path.isEmpty())
            return -1;
        quint64 base = m.start - m.offset;
        quint64 nearest = 0;
        for (const Mapping &other : maps) {
            if (other.path == m.path && other.offset == 0 && other.start <= m.start
                && other.start >= nearest) {
                nearest = other.start;
                base = other.start;
            }
        }
        for (qsizetype i = 0; i < modules.size(); ++i) {
            if (modules.at(i).path == m.path && modules.at(i).base == base)
                return static_cast<int>(i);
        }
        modules.append({ m.path, base });
        return static_cast<int>(modules.size() - 1);
    }
    return -1;
}

/// @brief The index in @p modules of the macOS image that holds @p pc: the one with the
///        highest header at or below it; -1 if none.
inline int macModule(quint64 pc, const QList<Module> &modules)
{
    int index = -1;
    quint64 best = 0;
    for (qsizetype i = 0; i < modules.size(); ++i) {
        const quint64 base = modules.at(i).base;
        if (base <= pc && base >= best) {
            best = base;
            index = static_cast<int>(i);
        }
    }
    return index;
}

/// @brief Sets the field of @p r, or adds the register or word to @p stack, that the record's
///        line @p key / @p value gives.
inline void readField(Report &r, StackWords &stack, const QString &key, const QString &value)
{
    if (key == QLatin1String("pid")) {
        r.pid = value.toLongLong();
    } else if (key == QLatin1String("signal")) {
        r.signal = value.toInt();
    } else if (key == QLatin1String("time")) {
        r.time = QDateTime::fromSecsSinceEpoch(value.toLongLong(), QTimeZone::UTC);
    } else if (key == QLatin1String("frame")) {
        r.frames << value.toULongLong(nullptr, 16);
    } else if (key == QLatin1String("at")) {
        r.at = value.toULongLong(nullptr, 16);
    } else if (key == QLatin1String("gaveup")) {
        r.gaveUp = true;
    } else if (key == QLatin1String("end")) {
        r.complete = value == QLatin1String("1");
    } else if (key == QLatin1String("reg")) {
        stack.registers.append({ value.section(u' ', 0, 0).toInt(),
                                 value.section(u' ', 1).toULongLong(nullptr, 16) });
    } else if (key == QLatin1String("stack")) {
        stack.words.append({ value.section(u' ', 0, 0).toULongLong(nullptr, 16),
                             value.section(u' ', 1).toULongLong(nullptr, 16) });
    } else if (key == QLatin1String("lr")) {
        r.linkRegister = static_cast<int>(r.frames.size());
        r.frames << value.toULongLong(nullptr, 16);
    } else if (key == QLatin1String("image")) {
        r.modules.append(
                { value.section(u' ', 1), value.section(u' ', 0, 0).toULongLong(nullptr, 16) });
    }
}

} // namespace Detail

/// @brief The record in @p data, if it is one. A stack in it is unwound, with the files the
///        crashed process had mapped (design 0147).
inline std::optional<Report> parse(const QByteArray &data)
{
    const QStringList lines = QString::fromUtf8(data).split(u'\n');
    if (lines.isEmpty() || lines.first() != QLatin1String(kHeader))
        return std::nullopt;
    Report r;
    Detail::StackWords stack;
    QList<Detail::Mapping> maps;
    const qsizetype mapsAt = lines.indexOf(QStringLiteral("maps"));
    for (qsizetype i = 1; i < lines.size(); ++i) {
        if (mapsAt > 0 && i > mapsAt) {
            if (const auto m = Detail::parseMapping(lines.at(i))) {
                maps << *m;
                continue;
            }
            // The frames come after the mappings, which are safe to write.
            Detail::readField(r, stack, lines.at(i).section(u' ', 0, 0),
                              lines.at(i).section(u' ', 1));
        } else if (i != mapsAt) {
            Detail::readField(r, stack, lines.at(i).section(u' ', 0, 0),
                              lines.at(i).section(u' ', 1));
        }
    }
    if (r.pid <= 0 || r.signal == 0)
        return std::nullopt;
    if (r.frames.isEmpty()) {
        const Detail::Unwound found =
                Detail::unwind(stack, r.at, maps, r.time.isValid() ? r.time.toSecsSinceEpoch() : 0);
        r.frames = found.frames;
        r.unwound = !found.frames.isEmpty();
        r.gaveUp = r.gaveUp || found.lost;
        r.missing = found.missing;
    }
    if (r.frames.isEmpty() && r.at != 0)
        r.frames << r.at; // no stack, or none that this program can unwind
    for (const quint64 pc : std::as_const(r.frames)) {
        r.frameModules << (maps.isEmpty() ? Detail::macModule(pc, r.modules)
                                          : Detail::linuxModule(pc, maps, r.modules));
    }
    return r;
}

/// @brief Writes the frames of @p report, unwound from the record @p data, into the record at
///        @p file in place of its stack: a module's file may be replaced later, as by a rebuild,
///        and its tables with it (design 0147). Not if a file was missing, as in another
///        container, where another program may find it; nor if the record changed meanwhile.
inline void keepFrames(const QString &file, const QByteArray &data, const Report &report)
{
    if (!report.unwound || !report.complete || !report.missing.isEmpty()
        || !LocalName::ownedHere(file)) {
        return;
    }
    QByteArray kept;
    for (const QByteArray &line : data.split('\n')) {
        if (!line.isEmpty() && !line.startsWith("reg ") && !line.startsWith("stack "))
            kept += line + '\n';
    }
    for (const quint64 pc : report.frames)
        kept += "frame 0x" + QByteArray::number(pc, 16) + '\n';
    if (report.gaveUp)
        kept += "gaveup 1\n";
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(kept) != kept.size())
        return;
    QFile now(file);
    if (now.open(QIODevice::ReadOnly) && now.readAll() == data)
        out.commit(); // at worst the next reader unwinds it again
}

/// @brief The record at @p file, if it is one that this user wrote; with its frames written
///        back, as keepFrames() does.
inline std::optional<Report> read(const QString &file)
{
    QFile f(file);
    if (!LocalName::ownedHere(file) || !f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray data = f.readAll();
    f.close();
    auto report = parse(data);
    if (report)
        keepFrames(file, data, *report);
    return report;
}

/// @brief Frame @p i of @p r as "module+0xoffset", or its address if no module had it.
inline QString frameText(const Report &r, qsizetype i)
{
    const int m = r.frameModules.value(i, -1);
    const quint64 pc = r.frames.at(i);
    if (m < 0)
        return QStringLiteral("0x") + QString::number(pc, 16);
    const Module &module = r.modules.at(m);
    return QFileInfo(module.path).fileName() + QStringLiteral("+0x")
            + QString::number(pc - module.base, 16);
}

/// @brief @p r as a stall's samples are, so that `sonde symbolize` names its frames: one
///        sample, with "frames" ("module", "offset", and "linkRegister" for the one from
///        there) and "modules" ("name", "path", "base").
///        Only the modules its frames are in.
inline QJsonObject asSamples(const Report &r, const QString &title)
{
    QJsonArray frames;
    QJsonArray modules;
    QList<int> used; // the index in modules of each module of r, or -1
    for (qsizetype i = 0; i < r.modules.size(); ++i)
        used << -1;
    for (qsizetype i = 0; i < r.frames.size(); ++i) {
        const int m = r.frameModules.value(i, -1);
        QJsonObject frame;
        if (i == r.linkRegister)
            frame.insert(QStringLiteral("linkRegister"), true);
        if (m < 0) {
            frame.insert(QStringLiteral("module"), -1);
            frame.insert(QStringLiteral("offset"), static_cast<qint64>(r.frames.at(i)));
            frames.append(frame);
            continue;
        }
        const Module &module = r.modules.at(m);
        if (used.at(m) < 0) {
            used.replace(m, static_cast<int>(modules.size()));
            modules.append(
                    QJsonObject{ { QStringLiteral("name"), QFileInfo(module.path).fileName() },
                                 { QStringLiteral("path"), module.path },
                                 { QStringLiteral("base"),
                                   QStringLiteral("0x") + QString::number(module.base, 16) },
                                 { QStringLiteral("buildId"), QString() } });
        }
        frame.insert(QStringLiteral("module"), used.at(m));
        frame.insert(QStringLiteral("offset"), static_cast<qint64>(r.frames.at(i) - module.base));
        frames.append(frame);
    }
    return QJsonObject{ { QStringLiteral("title"), title },
                        { QStringLiteral("samples"),
                          QJsonArray{ QJsonObject{ { QStringLiteral("frames"), frames } } } },
                        { QStringLiteral("modules"), modules } };
}

/// @brief Why the frames of @p r may be too few, as a sentence after a space, or empty.
inline QString cutShortNote(const Report &r)
{
    if (!r.missing.isEmpty()) {
        return QStringLiteral(" The stack can't be followed further: %1 isn't here, or changed "
                              "since it was loaded.")
                .arg(r.missing);
    }
    // Further up, what is missing is no matter: the frames shown are there.
    if (r.gaveUp && r.frames.size() < kFramesShown)
        return QStringLiteral(" The stack was too damaged, or too deep, to follow further.");
    return { };
}

/// @brief What became of the application that listened on the local socket @p name (a name
///        or a path), when nothing answers there: that it crashed, with the signal and where,
///        from its record; that it ended without shutting Sonde down; or empty, if it shut
///        down, is still running, or nothing says (Windows).
inline QString endedNote(const QString &name)
{
    const QString socket = socketPathOf(name);
    const qint64 pid = LocalName::markedPid(socket);
    if (pid <= 0 || LocalName::isAlive(pid))
        return { };
    const QString file = path(socket);
    const auto report = read(file);
    if (!report || report->pid != pid) {
        return QStringLiteral("The application (pid %1) ended without shutting Sonde down: it "
                              "crashed, was killed, or exited without closing Sonde's server.")
                .arg(pid);
    }
    QString text = QStringLiteral("The application (pid %1) crashed: %2, at %3 UTC.")
                           .arg(pid)
                           .arg(signalName(report->signal),
                                report->time.toString(QStringLiteral("HH:mm:ss")));
    if (!report->frames.isEmpty()) {
        QStringList shown;
        qsizetype i = 0;
        for (; i < report->frames.size() && shown.size() < kFramesShown; ++i) {
            if (i != report->linkRegister) // it may not be a caller: only names can tell
                shown << frameText(*report, i);
        }
        text += QStringLiteral(" Where: %1%2. To name the frames: sonde symbolize %3")
                        .arg(shown.join(QStringLiteral(", in ")),
                             report->frames.size() > i ? QStringLiteral(", and on") : QString(),
                             file);
        text += cutShortNote(*report);
    }
    return text;
}

} // namespace Sonde::CrashReport
