/// @file symbolize.cpp
/// @brief `sonde symbolize` (design 0016).

#include "symbolize.h"

#include "crashreport_p.h"

#include "commands.h"
#include "common.h"

#include "stackcapture_p.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QSysInfo>
#include <QtCore/QTimeZone>
#include <QtCore/QtEndian>

#include <cstring>
#include <functional>
#include <optional>

namespace Sonde::Cli {

namespace {

/// @brief @p size bytes of @p file at @p offset; shorter at the end of the file.
QByteArray readAt(QFile &file, qint64 offset, qint64 size)
{
    if (!file.seek(offset))
        return { };
    return file.read(size);
}

/// @brief An unsigned little-endian integer of @p N bytes at @p at in @p data, or 0.
template <typename T>
T le(const QByteArray &data, qsizetype at)
{
    if (at < 0 || at + static_cast<qsizetype>(sizeof(T)) > data.size())
        return 0;
    return qFromLittleEndian<T>(data.constData() + at);
}

/// @brief A big-endian 32-bit integer at @p at in @p data, or 0.
quint32 be32(const QByteArray &data, qsizetype at)
{
    if (at < 0 || at + 4 > data.size())
        return 0;
    return qFromBigEndian<quint32>(data.constData() + at);
}

/// @brief The facts of a 64-bit little-endian ELF file.
BinaryFacts elfFacts(QFile &file)
{
    BinaryFacts facts;
    facts.readable = true;
    const QByteArray header = readAt(file, 0, 64);
    if (header.size() < 64 || header.at(4) != 2 || header.at(5) != 1)
        return facts; // not ELF64 little-endian
    const auto phoff = le<quint64>(header, 32);
    const auto phentsize = le<quint16>(header, 54);
    const auto phnum = le<quint16>(header, 56);
    const QByteArray table =
            readAt(file, static_cast<qint64>(phoff), static_cast<qint64>(phentsize) * phnum);
    quint64 lowest = ~static_cast<quint64>(0);
    for (int i = 0; i < phnum; ++i) {
        const qsizetype at = static_cast<qsizetype>(i) * phentsize;
        const auto type = le<quint32>(table, at);
        const auto offset = le<quint64>(table, at + 8);
        const auto vaddr = le<quint64>(table, at + 16);
        const auto filesz = le<quint64>(table, at + 32);
        if (type == 1) { // PT_LOAD
            lowest = qMin(lowest, vaddr);
        } else if (type == 4 && facts.buildId.isEmpty()) { // PT_NOTE
            const QByteArray notes =
                    readAt(file, static_cast<qint64>(offset), static_cast<qint64>(filesz));
            qsizetype p = 0;
            while (p + 12 <= notes.size()) {
                const auto namesz = le<quint32>(notes, p);
                const auto descsz = le<quint32>(notes, p + 4);
                const auto ntype = le<quint32>(notes, p + 8);
                const qsizetype name = p + 12;
                const qsizetype desc = name + ((namesz + 3) & ~3U);
                if (ntype == 3 && namesz == 4 && notes.mid(name, 3) == "GNU") // NT_GNU_BUILD_ID
                    facts.buildId = QString::fromLatin1(notes.mid(desc, descsz).toHex());
                p = desc + ((descsz + 3) & ~3U);
            }
        }
    }
    // A full symbol table (SHT_SYMTAB), or only the exported symbols (a stripped file)?
    const auto shoff = le<quint64>(header, 40);
    const auto shentsize = le<quint16>(header, 58);
    const auto shnum = le<quint16>(header, 60);
    const QByteArray sections =
            readAt(file, static_cast<qint64>(shoff), static_cast<qint64>(shentsize) * shnum);
    facts.symbolTable = false;
    for (int i = 0; i < shnum && !facts.symbolTable; ++i)
        facts.symbolTable = le<quint32>(sections, static_cast<qsizetype>(i) * shentsize + 4) == 2;
    // The application gives offsets from where the lowest segment is loaded; the file's
    // addresses start at its link address (0 unless it isn't position-independent).
    if (lowest != ~static_cast<quint64>(0))
        facts.linkedBase = lowest & ~static_cast<quint64>(0xfff);
    return facts;
}

/// @brief The UUID of the Mach-O image at @p offset in @p file (a thin image, or a slice).
QString machUuid(QFile &file, qint64 offset)
{
    const QByteArray header = readAt(file, offset, 32);
    if (le<quint32>(header, 0) != 0xfeedfacfU) // MH_MAGIC_64
        return { };
    const auto ncmds = le<quint32>(header, 16);
    const auto sizeofcmds = le<quint32>(header, 20);
    const QByteArray cmds = readAt(file, offset + 32, sizeofcmds);
    qsizetype p = 0;
    for (quint32 i = 0; i < ncmds && p + 8 <= cmds.size(); ++i) {
        const auto cmd = le<quint32>(cmds, p);
        const auto size = le<quint32>(cmds, p + 4);
        if (cmd == 0x1b) // LC_UUID
            return QString::fromLatin1(cmds.mid(p + 8, 16).toHex());
        if (size == 0)
            break;
        p += size;
    }
    return { };
}

/// @brief The facts of a Mach-O file, thin or universal (the slice of this machine).
BinaryFacts machFacts(QFile &file)
{
    BinaryFacts facts;
    facts.readable = true;
    const QByteArray header = readAt(file, 0, 8);
    if (be32(header, 0) == 0xcafebabeU) { // FAT_MAGIC
        const quint32 count = be32(header, 4);
        const quint32 wanted = QSysInfo::currentCpuArchitecture() == QLatin1String("arm64")
                ? 0x0100000cU // CPU_TYPE_ARM64
                : 0x01000007U; // CPU_TYPE_X86_64
        const QByteArray archs = readAt(file, 8, static_cast<qint64>(count) * 20);
        for (quint32 i = 0; i < count; ++i) {
            if (be32(archs, static_cast<qsizetype>(i) * 20) == wanted) {
                facts.buildId = machUuid(file, be32(archs, static_cast<qsizetype>(i) * 20 + 8));
                break;
            }
        }
    } else {
        facts.buildId = machUuid(file, 0);
    }
    return facts;
}

/// @brief A frame's name, and its source file and line, as a tool printed them.
struct Named
{
    QString name; ///< Empty if unknown.
    QString file; ///< Empty if unknown.
    int line = 0; ///< 0 if unknown.
    bool certain = false; ///< The address is within the function's size, in a stripped file.
};

/// @brief Runs @p program with @p args, returning its standard output, or nothing.
std::optional<QString> runTool(const QString &program, const QStringList &args)
{
    const QString path = QStandardPaths::findExecutable(program);
    if (path.isEmpty())
        return std::nullopt;
    QProcess process;
    process.start(path, args);
    if (!process.waitForFinished(60000) || process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0) {
        return std::nullopt;
    }
    return QString::fromLocal8Bit(process.readAllStandardOutput());
}

/// @brief "file:line", or "file:line:column", with an optional " (discriminator N)".
Named withFileLine(Named named, QString location)
{
    location = location.section(QStringLiteral(" (discriminator"), 0, 0).trimmed();
    static const QRegularExpression re(QStringLiteral("^(.+?):(\\d+)(?::\\d+)?$"));
    const auto m = re.match(location);
    if (m.hasMatch() && m.captured(1) != QLatin1String("??")) {
        named.file = m.captured(1);
        named.line = m.captured(2).toInt();
    }
    return named;
}

/// @brief Names @p addresses (the file's own addresses, as hex) in the ELF file @p path,
///        with addr2line, or llvm-symbolizer if there is no addr2line.
std::optional<QList<Named>> nameInElf(const QString &path, const QStringList &addresses)
{
    QList<Named> out;
    if (const auto text = runTool(QStringLiteral("addr2line"),
                                  QStringList{ QStringLiteral("-f"), QStringLiteral("-C"),
                                               QStringLiteral("-e"), path }
                                          + addresses)) {
        const QStringList lines = text->split(QLatin1Char('\n'));
        for (qsizetype i = 0; i + 1 < lines.size() && out.size() < addresses.size(); i += 2) {
            Named n;
            if (lines.at(i) != QLatin1String("??"))
                n.name = lines.at(i);
            out << withFileLine(n, lines.at(i + 1));
        }
        return out;
    }
    if (const auto text = runTool(QStringLiteral("llvm-symbolizer"),
                                  QStringList{ QStringLiteral("--obj=") + path } + addresses)) {
        for (const QString &block : text->split(QStringLiteral("\n\n"), Qt::SkipEmptyParts)) {
            const QStringList lines = block.split(QLatin1Char('\n'));
            Named n;
            if (lines.value(0) != QLatin1String("??"))
                n.name = lines.value(0);
            out << withFileLine(n, lines.value(1));
        }
        return out;
    }
    return std::nullopt;
}

/// @brief The names in @p named, which no tool may have given, with those that the ELF file
///        @p path, linked at @p linkedBase, exports for @p addresses (as hex) in place of the
///        guesses of a tool that has no symbol table to go by (design 0153).
std::optional<QList<Named>> withExportedNames(std::optional<QList<Named>> named,
                                              const QString &path, quint64 linkedBase,
                                              const QStringList &addresses)
{
#if defined(Q_OS_LINUX)
    namespace Table = Sonde::Detail::ElfTable;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return named;
    const auto header = Table::headerOf(file);
    if (!header)
        return named;
    const Table::Table functions = Table::functionsOf(file, *header, true);
    if (!named)
        named.emplace();
    while (named->size() < addresses.size())
        named->append(Named());
    for (qsizetype i = 0; i < addresses.size(); ++i) {
        Named n = named->at(i);
        if (!n.file.isEmpty())
            continue; // from debug information
        const QByteArray name =
                Table::nameAt(functions, addresses.at(i).toULongLong(nullptr, 16) - linkedBase);
        if (name.isEmpty())
            continue;
        n.name = Sonde::Detail::demangled(name.constData());
        n.certain = true;
        named->replace(i, n);
    }
#else
    Q_UNUSED(path);
    Q_UNUSED(linkedBase);
    Q_UNUSED(addresses);
#endif
    return named;
}

/// @brief Names @p addresses (as loaded at @p base, as hex) in the Mach-O file @p path,
///        with atos.
std::optional<QList<Named>> nameInMachO(const QString &path, const QString &base,
                                        const QStringList &addresses)
{
    const auto text = runTool(QStringLiteral("atos"),
                              QStringList{ QStringLiteral("-o"), path, QStringLiteral("-l"), base }
                                      + addresses);
    if (!text)
        return std::nullopt;
    // "name (in module) (file.cpp:88)", "name (in module) + 12", or the address if unknown.
    static const QRegularExpression location(QStringLiteral("\\(([^()]+:\\d+)\\)\\s*$"));
    QList<Named> out;
    for (const QString &line : text->split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        Named n;
        if (!line.startsWith(QLatin1String("0x"))) {
            n.name = line.section(QStringLiteral(" (in "), 0, 0);
            if (const auto m = location.match(line); m.hasMatch())
                n = withFileLine(n, m.captured(1));
        }
        out << n;
    }
    return out;
}

} // namespace

BinaryFacts binaryFacts(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    const QByteArray magic = readAt(file, 0, 4);
    if (magic
        == QByteArray("\x7f"
                      "ELF",
                      4))
        return elfFacts(file);
    if (le<quint32>(magic, 0) == 0xfeedfacfU || be32(magic, 0) == 0xcafebabeU)
        return machFacts(file);
    BinaryFacts facts;
    facts.readable = true;
    return facts;
}

namespace {

/// @brief The title findStalls() gives `currentStall`.
constexpr QLatin1StringView kInProgress("The stall in progress");

} // namespace

QList<std::pair<QString, QJsonObject>> findStalls(const QJsonValue &json)
{
    QList<std::pair<QString, QJsonObject>> out;
    const std::function<void(const QJsonValue &, const QString &)> walk =
            [&](const QJsonValue &value, const QString &title) {
                if (value.isArray()) {
                    for (const auto &v : value.toArray())
                        walk(v, title);
                    return;
                }
                if (!value.isObject())
                    return;
                const QJsonObject o = value.toObject();
                if (o.value(QStringLiteral("samples")).isArray()
                    && o.value(QStringLiteral("modules")).isArray()) {
                    // A stall written by `sonde symbolize --json` keeps its title.
                    out.append({ o.value(QStringLiteral("title")).toString(title), o });
                    return;
                }
                for (auto it = o.begin(); it != o.end(); ++it) {
                    QString inner = title;
                    if (it.key() == QLatin1String("currentStall")) {
                        inner = kInProgress;
                    } else if (it.key() == QLatin1String("data")
                               && o.contains(QStringLiteral("sequence"))) {
                        const QJsonObject data = it.value().toObject();
                        // A delay isn't a block: nothing held the thread (design 0080).
                        const QString how = data.value(QStringLiteral("delayed")).toBool()
                                ? QStringLiteral("timers delayed about")
                                : QStringLiteral("blocked for about");
                        inner = QStringLiteral("Stall #%1, %2, %3 %4 ms")
                                        .arg(o.value(QStringLiteral("sequence")).toInteger())
                                        .arg(o.value(QStringLiteral("timestamp")).toString(), how)
                                        .arg(data.value(QStringLiteral("blockedMs")).toInteger());
                        // Another event's stack (design 0150).
                        if (!data.contains(QStringLiteral("blockedMs"))) {
                            inner = QStringLiteral("Event #%1, %2, %3")
                                            .arg(o.value(QStringLiteral("sequence")).toInteger())
                                            .arg(o.value(QStringLiteral("timestamp")).toString(),
                                                 o.value(QStringLiteral("message"))
                                                         .toString()
                                                         .section(QStringLiteral("; the stack:"), 0,
                                                                  0));
                        }
                    }
                    walk(it.value(), inner);
                }
            };
    walk(json, QStringLiteral("Stall"));
    return out;
}

QList<std::pair<QString, QJsonObject>>
lastStall(const QList<std::pair<QString, QJsonObject>> &stalls)
{
    for (const auto &stall : stalls) {
        if (stall.first == kInProgress)
            return { stall };
    }
    return stalls.isEmpty() ? stalls : stalls.last(1); // events are oldest first
}

QJsonObject withRecentStalls(QJsonObject status, const QJsonObject &events)
{
    if (const QJsonValue stalls = events.value(QStringLiteral("events")); stalls.isArray())
        status.insert(QStringLiteral("recentStalls"), stalls);
    return status;
}

QJsonArray foldedAgain(QJsonArray samples, const QJsonArray &modules)
{
    for (qsizetype i = 0; i < samples.size(); ++i) {
        QJsonObject sample = samples.at(i).toObject();
        // An event's own stack has no time, and keeps its top five (design 0152).
        const auto top = sample.contains(QStringLiteral("atMs")) ? Detail::TopFrames::WhereAndCalled
                                                                 : Detail::TopFrames::Five;
        sample.insert(QStringLiteral("frames"),
                      Detail::foldLibraryFrames(sample.value(QStringLiteral("frames")).toArray(),
                                                modules, top));
        samples.replace(i, sample);
    }
    return samples;
}

namespace {

/// @brief Where an unnamed frame is in a stall's samples.
struct Spot
{
    qsizetype sample = 0; ///< Index of the sample.
    qsizetype frame = 0; ///< Index of the frame in it.
};

/// @brief The unnamed frames of @p samples in module @p module, and the address to look up
///        for each (a return address points after its call: the byte before it is looked
///        up), as the naming tool wants it: the file's own address on Linux, the loaded one
///        (@p base) on macOS.
std::pair<QList<Spot>, QStringList> unnamedFrames(const QJsonArray &samples, int module,
                                                  quint64 base, const BinaryFacts &facts, bool elf)
{
    QList<Spot> spots;
    QStringList addresses;
    for (qsizetype s = 0; s < samples.size(); ++s) {
        const QJsonArray frames =
                samples.at(s).toObject().value(QStringLiteral("frames")).toArray();
        for (qsizetype f = 0; f < frames.size(); ++f) {
            const QJsonObject frame = frames.at(f).toObject();
            if (frame.value(QStringLiteral("module")).toInt(-1) != module
                || frame.contains(QStringLiteral("name"))) {
                continue;
            }
            const auto offset =
                    static_cast<quint64>(frame.value(QStringLiteral("offset")).toInteger())
                    - (f == 0 ? 0 : 1);
            spots.append({ s, f });
            addresses << QStringLiteral("0x")
                            + QString::number(elf ? facts.linkedBase + offset : base + offset, 16);
        }
    }
    return { spots, addresses };
}

/// @brief Puts the names in @p named into the frames of @p samples at @p spots. Without a
///        full symbol table (@p symbolTable false), only names with a source line, or that the
///        file exports, are sure; the others are left out. @return How many were left out.
int applyNames(QJsonArray &samples, const QList<Spot> &spots, const QList<Named> &named,
               bool symbolTable)
{
    int guesses = 0;
    for (qsizetype i = 0; i < spots.size() && i < named.size(); ++i) {
        const Named &n = named.at(i);
        if (n.name.isEmpty())
            continue;
        if (!symbolTable && n.file.isEmpty() && !n.certain) {
            ++guesses;
            continue;
        }
        QJsonObject sample = samples.at(spots.at(i).sample).toObject();
        QJsonArray frames = sample.value(QStringLiteral("frames")).toArray();
        QJsonObject frame = frames.at(spots.at(i).frame).toObject();
        frame.insert(QStringLiteral("name"), n.name);
        if (!n.file.isEmpty()) {
            frame.insert(QStringLiteral("file"), n.file);
            frame.insert(QStringLiteral("line"), n.line);
        }
        frames.replace(spots.at(i).frame, frame);
        sample.insert(QStringLiteral("frames"), frames);
        samples.replace(spots.at(i).sample, sample);
    }
    return guesses;
}

/// @brief Why the frames of @p module can't be named from @p facts, or an empty string.
///        Adds a note to @p notes if they can, but unchecked.
QString whyNotNamed(const QJsonObject &module, const BinaryFacts &facts, QStringList &notes)
{
    const QString path = module.value(QStringLiteral("path")).toString();
    const QString name = module.value(QStringLiteral("name")).toString();
    if (!facts.readable)
        return QStringLiteral("%1: %2 can't be read, so its frames stay unnamed").arg(name, path);
    const QString expected = module.value(QStringLiteral("buildId")).toString();
    if (!expected.isEmpty() && !facts.buildId.isEmpty() && expected != facts.buildId) {
        return QStringLiteral("%1: %2 was rebuilt since these samples, so its frames stay "
                              "unnamed")
                .arg(name, path);
    }
    if (expected.isEmpty() || facts.buildId.isEmpty()) {
        notes << QStringLiteral("%1: no build ID to check %2 against; its names may be wrong if "
                                "it was rebuilt (link with -Wl,--build-id)")
                         .arg(name, path);
    }
    return { };
}

} // namespace

namespace {

/// @brief @p samples without a frame a crash's record took from the link register that is in
///        the same function as the one before it: a value left from an earlier call, not a
///        caller, as FrameNamer::frames() leaves out of a stall's.
QJsonArray withoutStaleLinkRegister(QJsonArray samples)
{
    const QString name = QStringLiteral("name");
    const QString mark = QStringLiteral("linkRegister");
    for (qsizetype s = 0; s < samples.size(); ++s) {
        QJsonObject sample = samples.at(s).toObject();
        const QJsonArray before = sample.value(QStringLiteral("frames")).toArray();
        QJsonArray frames;
        for (const auto &value : before) {
            QJsonObject frame = value.toObject();
            const bool fromRegister = frame.take(mark).toBool();
            if (fromRegister && !frames.isEmpty() && !frame.value(name).toString().isEmpty()
                && frame.value(name) == frames.last().toObject().value(name)) {
                continue;
            }
            frames.append(frame);
        }
        sample.insert(QStringLiteral("frames"), frames);
        samples.replace(s, sample);
    }
    return samples;
}

} // namespace

QJsonObject nameFrames(QJsonObject stall, QStringList &notes)
{
#if defined(Q_OS_WIN)
    notes << QStringLiteral("On Windows the application names frames itself, from the PDBs it "
                            "finds; a frame without a name has no PDB beside its module");
    return stall;
#endif
    const bool elf = !QSysInfo::kernelType().startsWith(QLatin1String("darwin"));
    const QJsonArray modules = stall.value(QStringLiteral("modules")).toArray();
    QJsonArray samples = stall.value(QStringLiteral("samples")).toArray();
    for (qsizetype m = 0; m < modules.size(); ++m) {
        const QJsonObject module = modules.at(m).toObject();
        const QString path = module.value(QStringLiteral("path")).toString();
        const quint64 base =
                module.value(QStringLiteral("base")).toString().toULongLong(nullptr, 16);
        const BinaryFacts facts = binaryFacts(path);
        const auto [spots, addresses] =
                unnamedFrames(samples, static_cast<int>(m), base, facts, elf);
        if (spots.isEmpty())
            continue;
        if (const QString why = whyNotNamed(module, facts, notes); !why.isEmpty()) {
            notes << why;
            continue;
        }
        auto named = elf
                ? nameInElf(path, addresses)
                : nameInMachO(path, QStringLiteral("0x") + QString::number(base, 16), addresses);
        const bool noTool = !named;
        if (elf && !(named && facts.symbolTable))
            named = withExportedNames(std::move(named), path, facts.linkedBase, addresses);
        if (noTool) {
            // The file's own symbols give functions, not files and lines.
            notes << QStringLiteral("%1: no tool to %2 its frames (%3)")
                             .arg(module.value(QStringLiteral("name")).toString(),
                                  named ? QStringLiteral("give files and lines for")
                                        : QStringLiteral("name"),
                                  elf ? QStringLiteral("addr2line or llvm-symbolizer")
                                      : QStringLiteral("atos"));
        }
        if (!named)
            continue;
        if (const int guesses = applyNames(samples, spots, *named, facts.symbolTable)) {
            notes << QStringLiteral("%1: %2 is stripped, so %3 of its frames stay as offsets "
                                    "(a name would only be the nearest exported function, "
                                    "often wrong); install its debug symbols to name them")
                             .arg(module.value(QStringLiteral("name")).toString(), path)
                             .arg(guesses);
        }
    }
    stall.insert(QStringLiteral("samples"), withoutStaleLinkRegister(samples));
    return stall;
}

namespace {

/// @brief A crash's record as a stall's samples. The handler can't read build IDs, so a
///        module's file stands in for the one that crashed if it hasn't changed since: its
///        own build ID is taken; one changed after the crash is marked as rebuilt.
QJsonObject crashAsSamples(const CrashReport::Report &report, const QString &title)
{
    QJsonObject stall = CrashReport::asSamples(report, title);
    QJsonArray modules = stall.value(QStringLiteral("modules")).toArray();
    for (qsizetype i = 0; i < modules.size(); ++i) {
        QJsonObject module = modules.at(i).toObject();
        const QString path = module.value(QStringLiteral("path")).toString();
        const QDateTime changed = QFileInfo(path).lastModified(QTimeZone::UTC);
        module.insert(QStringLiteral("buildId"),
                      changed.isValid() && changed > report.time
                              ? QStringLiteral("changed after the crash")
                              : binaryFacts(path).buildId);
        modules.replace(i, module);
    }
    stall.insert(QStringLiteral("modules"), modules);
    return stall;
}

/// @brief The current and the recent stalls of the application that @p client talks to.
/// @param last Only the one in progress, or else the newest, is wanted: app_status has it.
QJsonValue stallsOf(Client &client, bool last)
{
    constexpr int kRecent = 3; // as many as app_status lists
    const auto call = [&client](const QString &tool, const QJsonObject &arguments) {
        return client
                .request(QStringLiteral("tools/call"),
                         { { QStringLiteral("name"), tool },
                           { QStringLiteral("arguments"), arguments } })
                .value(QStringLiteral("structuredContent"))
                .toObject();
    };
    QJsonObject status = call(QStringLiteral("app_status"), { });
    if (last)
        return status;
    return withRecentStalls(
            std::move(status),
            call(QStringLiteral("event_read"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("stalls") } },
                   { QStringLiteral("limit"), kRecent } }));
}

/// @brief The stalls, or the crash, in the file @p input, or standard input for "-".
/// @param crash Set when it is a crash's record.
QJsonValue samplesIn(const QString &input, bool &crash)
{
    QFile file(input);
    const bool open = input == QLatin1String("-") ? file.open(stdin, QIODevice::ReadOnly)
                                                  : file.open(QIODevice::ReadOnly);
    if (!open)
        fail(QStringLiteral("can't read %1").arg(input));
    const QByteArray data = file.readAll();
    crash = data.startsWith(CrashReport::kHeader);
    if (!crash) {
        QString error;
        const auto parsed = parseJson(data, &error);
        if (!parsed)
            fail(QStringLiteral("%1 is not JSON: %2").arg(input, error));
        return *parsed;
    }
    // A crash's record beside the socket (design 0139).
    const auto report = CrashReport::parse(data);
    if (!report)
        fail(QStringLiteral("%1 is a crash record that can't be read").arg(input));
    CrashReport::keepFrames(input, data, *report);
    if (const QString note = CrashReport::cutShortNote(*report); !note.isEmpty())
        printError(note.trimmed());
    return crashAsSamples(*report,
                          QStringLiteral("The crash of pid %1, %2, at %3 UTC")
                                  .arg(report->pid)
                                  .arg(CrashReport::signalName(report->signal),
                                       report->time.toString(QStringLiteral("HH:mm:ss"))));
}

} // namespace

void symbolizeCommand(const Options &options, const QStringList &args)
{
    const Arguments arguments = parseArguments(command(QStringLiteral("symbolize"))->spec, args);
    const bool json = arguments.flags.contains(QStringLiteral("--json"));
    bool crash = false;
    const QString input = arguments.positionals.value(0);
    QJsonValue source;
    if (input.isEmpty()) {
        Client client = clientFrom(options);
        source = stallsOf(client, arguments.flags.contains(QStringLiteral("--last")));
    } else {
        source = samplesIn(input, crash);
    }
    auto stalls = findStalls(source);
    if (arguments.flags.contains(QStringLiteral("--last")))
        stalls = lastStall(stalls);
    if (stalls.isEmpty()) {
        print(QStringLiteral("No stack samples: no stall was sampled (app_status says whether "
                             "samples are on)."));
        return;
    }
    QStringList notes;
    QJsonArray named;
    for (const auto &[title, stall] : stalls) {
        const QJsonObject done = nameFrames(stall, notes);
        if (json) {
            named.append(QJsonObject{
                    { QStringLiteral("title"), title },
                    { QStringLiteral("samples"), done.value(QStringLiteral("samples")) },
                    { QStringLiteral("modules"), done.value(QStringLiteral("modules")) } });
            continue;
        }
        print(title + QLatin1Char(':'));
        const QJsonArray samples = done.value(QStringLiteral("samples")).toArray();
        const QJsonArray modules = done.value(QStringLiteral("modules")).toArray();
        // A crash's one stack is shown whole.
        print(Detail::formatSamples(crash ? samples : foldedAgain(samples, modules), modules));
    }
    if (json)
        print(QString::fromUtf8(QJsonDocument(named).toJson(QJsonDocument::Indented)));
    notes.removeDuplicates();
    for (const QString &n : std::as_const(notes))
        printError(n);
}

} // namespace Sonde::Cli
