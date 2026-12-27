// Local socket transport specifics.

#include <sonde/server.h>

#include "crashreport_p.h"
#include "localname_p.h"
#include "testsupport.h"

#include <QtCore/QBuffer>
#include <QtCore/QTemporaryDir>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaEnum>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryFile>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <csignal>
#include <thread>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <tuple>

#include <gtest/gtest.h>

#if !defined(Q_OS_WIN)
#  include <sys/stat.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#  include <dlfcn.h>
#  include <poll.h>
#  include <sys/auxv.h>
#endif

using namespace Sonde;
using namespace SondeTest;

TEST(LocalTransport, NameInUseByLiveServer)
{
    const QString n = uniqueName(QStringLiteral("busy"));
    Server a;
    ASSERT_TRUE(a.listenLocal(n));
    Server b;
    EXPECT_FALSE(b.listenLocal(n));
    EXPECT_FALSE(b.isListeningLocal());
}

namespace {

/// @brief Warnings seen by warningsHandler().
QStringList &warnings()
{
    static QStringList list;
    return list;
}

/// @brief Message handler that records warnings in warnings().
void warningsHandler(QtMsgType type, const QMessageLogContext & /*unused*/, const QString &msg)
{
    if (type == QtWarningMsg)
        warnings() << msg;
}

} // namespace

TEST(LocalTransport, ARefusedNameSaysWhoHoldsIt)
{
    // Design 0105: the warning names the holder, and a record beside the socket says which
    // copy couldn't listen, until a copy listens on the name again.
    const QString n = uniqueName(QStringLiteral("held"));
    const qint64 self = QCoreApplication::applicationPid();
    auto a = std::make_unique<Server>();
    ASSERT_TRUE(a->listenLocal(n));
    warnings().clear();
    const QtMessageHandler original = qInstallMessageHandler(warningsHandler);
    Server b;
    const bool listened = b.listenLocal(n);
    qInstallMessageHandler(original);
    EXPECT_FALSE(listened);
    ASSERT_EQ(warnings().size(), 1) << warnings().join(u'\n').toStdString();
    EXPECT_TRUE(warnings().at(0).contains(
            QStringLiteral("is in use by another process: pid %1").arg(self)))
            << warnings().at(0).toStdString();

    const auto refusal = LocalName::readRefusal(n);
    ASSERT_TRUE(refusal.has_value());
    EXPECT_EQ(refusal->pid, self);
    EXPECT_EQ(refusal->holder, self); // the holder is this process too, here
    EXPECT_LE(refusal->at.secsTo(QDateTime::currentDateTimeUtc()), 60);
#ifdef Q_OS_UNIX
    EXPECT_EQ(QFile(LocalName::recordPath(n)).permissions()
                      & (QFileDevice::ReadGroup | QFileDevice::ReadOther),
              QFileDevice::Permissions());
#endif

    a.reset();
    ASSERT_TRUE(b.listenLocal(n));
    EXPECT_FALSE(QFile::exists(LocalName::recordPath(n)));
}

#if !defined(Q_OS_WIN)
namespace {

/// @brief Whether listeners() names @p n, held by this process.
bool listedHere(const QString &n)
{
    const QList<LocalName::Listener> all = LocalName::listeners();
    return std::any_of(all.cbegin(), all.cend(), [&n](const LocalName::Listener &l) {
        return l.name == n && l.pid == QCoreApplication::applicationPid();
    });
}

/// @brief Where a socket named @p n is: in the temporary directory, as Qt puts it.
QString socketPath(const QString &n)
{
    return QDir::tempPath() + u'/' + n;
}

} // namespace

TEST(LocalTransport, ASocketIsMarkedAsSondesWhileItListens)
{
    // Design 0136: a record beside the socket lets `sonde` tell Sonde's from other programs'.
    const QString n = uniqueName(QStringLiteral("marked"));
    {
        Server server;
        ASSERT_TRUE(server.listenLocal(n));
        EXPECT_EQ(LocalName::markedPid(socketPath(n)), QCoreApplication::applicationPid());
        EXPECT_EQ(QFile(LocalName::markerPath(socketPath(n))).permissions()
                          & (QFileDevice::ReadGroup | QFileDevice::ReadOther),
                  QFileDevice::Permissions());
        EXPECT_TRUE(listedHere(n));
        server.close();
        EXPECT_FALSE(QFile::exists(LocalName::markerPath(socketPath(n))));
    }
    EXPECT_FALSE(listedHere(n));
}

TEST(LocalTransport, AnotherProgramsSocketIsNotListed)
{
    // A socket without Sonde's record is another program's: it isn't named.
    const QString n = uniqueName(QStringLiteral("unmarked"));
    QLocalServer other;
    other.setSocketOptions(QLocalServer::UserAccessOption);
    ASSERT_TRUE(other.listen(n));
    EXPECT_FALSE(listedHere(n));
    // Nor is one whose record names another process than the one listening on it.
    LocalName::writeMarker(socketPath(n), QCoreApplication::applicationPid() + 100000);
    EXPECT_FALSE(listedHere(n));
    QFile::remove(LocalName::markerPath(socketPath(n)));
}
#endif

TEST(LocalTransport, ARefusalFromACopyThatEndedIsIgnored)
{
    // A record outlives a copy that was killed: readers trust it only while that copy runs.
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), { QStringLiteral("--gtest_list_tests") });
    ASSERT_TRUE(child.waitForStarted(30000));
    const qint64 ended = child.processId();
    ASSERT_TRUE(child.waitForFinished(30000));
    const QString n = uniqueName(QStringLiteral("ended"));
    LocalName::writeRefusal(n, ended, QCoreApplication::applicationPid());
    ASSERT_TRUE(QFile::exists(LocalName::recordPath(n)));
    EXPECT_FALSE(LocalName::readRefusal(n).has_value());
    LocalName::writeRefusal(n, QCoreApplication::applicationPid(), ended);
    EXPECT_TRUE(LocalName::readRefusal(n).has_value());
    QFile::remove(LocalName::recordPath(n));
}

TEST(LocalTransport, ARefusalIsNotWrittenThroughALink)
{
#ifdef Q_OS_UNIX
    // A link planted where the record goes must not make the application write to its
    // target: the record replaces the link instead.
    const QString n = uniqueName(QStringLiteral("link"));
    const QString target = QDir::temp().filePath(uniqueName(QStringLiteral("target")));
    {
        QFile f(target);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("keep");
    }
    const QString record = LocalName::recordPath(n);
    ASSERT_TRUE(QFile::link(target, record));
    LocalName::writeRefusal(n, QCoreApplication::applicationPid(), -1);
    QFile f(target);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_EQ(f.readAll(), QByteArray("keep"));
    EXPECT_FALSE(QFileInfo(record).isSymLink());
    EXPECT_TRUE(LocalName::readRefusal(n).has_value());
    QFile::remove(record);
    QFile::remove(target);
#else
    GTEST_SKIP() << "links in the temporary directory are a POSIX concern";
#endif
}

TEST(LocalTransport, StaleSocketFileIsReplaced)
{
#ifdef Q_OS_UNIX
    const QString n = uniqueName(QStringLiteral("stale"));
    const QString path = QDir::temp().filePath(n);
    {
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    }
    Server s;
    EXPECT_TRUE(s.listenLocal(n));
    const LocalClient c(n);
    EXPECT_TRUE(c.isConnected());
#else
    GTEST_SKIP() << "Unix domain sockets only";
#endif
}

TEST(LocalTransport, InvalidNameFails)
{
    Server s;
    EXPECT_FALSE(s.listenLocal(QString()));
}

TEST(LocalTransport, MessagesSplitAcrossWrites)
{
    const QString n = uniqueName(QStringLiteral("split"));
    Server s;
    ASSERT_TRUE(s.listenLocal(n));
    LocalClient c(n);
    c.sendRaw(R"({"jsonrpc":"2.0","id":1,)");
    spin(50);
    c.sendRaw(R"("method":"ping"})"
              "\n"
              R"({"jsonrpc":"2.0","id":2,"method":"ping"})"
              "\n");
    EXPECT_TRUE(c.waitForResponse(1).contains(QStringLiteral("result")));
    EXPECT_TRUE(c.waitForResponse(2).contains(QStringLiteral("result")));
}

TEST(LocalTransport, ResponseCarryingAMethodIsIgnored)
{
    // Found by fuzz_jsonrpc: a message with "id", "method" and "result" is a
    // response to the transport (no reply expected) but was dispatched as a
    // request, which called an empty reply function and terminated the app.
    const QString n = uniqueName(QStringLiteral("respmethod"));
    Server s;
    ASSERT_TRUE(s.listenLocal(n));
    LocalClient c(n);
    c.sendRaw(R"({"jsonrpc":"2.0","id":8,"method":"ping","result":{}})"
              "\n"
              R"({"jsonrpc":"2.0","id":9,"method":"tools/call","error":{}})"
              "\n"
              R"({"jsonrpc":"2.0","id":10,"method":"ping"})"
              "\n");
    EXPECT_TRUE(c.waitForResponse(10).contains(QStringLiteral("result")));
}

TEST(LocalTransport, ServerClosesClientsOnClose)
{
    const QString n = uniqueName(QStringLiteral("close"));
    Server s;
    ASSERT_TRUE(s.listenLocal(n));
    LocalClient c(n);
    c.initialize();
    EXPECT_TRUE(waitUntil([&] { return s.sessionCount() == 1; }));
    s.close();
    EXPECT_TRUE(waitUntil([&] { return !c.isConnected(); }));
}

TEST(LocalTransport, ALineIsHandledOnceWhenAToolRunsAnEventLoop)
{
    // A tool that runs an event loop (a modal dialog, say): what arrives
    // meanwhile is handled in that loop, and the tool's own line only once.
    const QString n = uniqueName(QStringLiteral("nested"));
    Server s;
    int nestCalls = 0;
    int countCalls = 0;
    bool countedInside = false; // "count" ran while "nest" was still running
    std::unique_ptr<LocalClient> c;
    ToolDefinition count;
    count.name = QStringLiteral("count");
    s.addTool(count, [&](const QJsonObject &) {
        ++countCalls;
        return ToolResult::text(QStringLiteral("counted"));
    });
    ToolDefinition nest;
    nest.name = QStringLiteral("nest");
    s.addTool(nest, [&](const QJsonObject &) {
        if (++nestCalls == 1) {
            c->sendRequest(QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("count") } });
            countedInside = waitUntil([&] { return countCalls > 0; });
        }
        return ToolResult::text(QStringLiteral("nested"));
    });
    ASSERT_TRUE(s.listenLocal(n));
    c = std::make_unique<LocalClient>(n);
    c->initialize();
    EXPECT_EQ(c->callToolText(QStringLiteral("nest")), QStringLiteral("nested"));
    EXPECT_TRUE(countedInside);
    EXPECT_EQ(nestCalls, 1);
    EXPECT_EQ(countCalls, 1);
}

#if !defined(Q_OS_WIN)
namespace {

/// @brief Runs the crashing program on a socket named @p n, as runToCrash() does.
bool crashChild(const QString &n, const QStringList &args = { }, const QStringList &env = { })
{
    return runToCrash(QStringLiteral(SONDE_CRASH_CHILD), QStringList{ n } + args, env);
}

/// @brief Whether a signal the application handles itself is recorded: not on macOS, which
///        doesn't say how the handler was installed.
#  if defined(Q_OS_MACOS)
constexpr bool kRecordsHandled = false;
#  else
constexpr bool kRecordsHandled = true;
#  endif

/// @brief The bytes of the file @p path.
QByteArray contents(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

/// @brief Removes what a crashed copy on socket @p n left.
void removeLeftovers(const QString &n)
{
    QFile::remove(socketPath(n));
    QFile::remove(LocalName::markerPath(socketPath(n)));
    QFile::remove(CrashReport::path(socketPath(n)));
}

} // namespace

TEST(CrashRecord, AFatalSignalIsRecordedBesideTheSocket)
{
    // Design 0139: the signal, and the crashed thread's stack, from the crash itself.
    const QString n = uniqueName(QStringLiteral("crash"));
    ASSERT_TRUE(crashChild(n));
    const auto report = CrashReport::read(CrashReport::path(socketPath(n)));
    ASSERT_TRUE(report);
    EXPECT_EQ(report->pid, LocalName::markedPid(socketPath(n)));
    EXPECT_EQ(report->signal, SIGSEGV);
    EXPECT_LE(std::abs(report->time.secsTo(QDateTime::currentDateTimeUtc())), 60);
    ASSERT_FALSE(report->frames.isEmpty());
    // The first frame is in the program, where it faulted, not in Sonde's handler.
    ASSERT_GE(report->frameModules.value(0, -1), 0);
    EXPECT_EQ(QFileInfo(report->modules.at(report->frameModules.at(0)).path).fileName(),
              QFileInfo(QStringLiteral(SONDE_CRASH_CHILD)).fileName());
    // And what is said where nothing answers now.
    const QString note = CrashReport::endedNote(n);
    EXPECT_TRUE(note.contains(QStringLiteral("crashed: SIGSEGV"))) << note.toStdString();
    EXPECT_TRUE(note.contains(QStringLiteral("sonde symbolize"))) << note.toStdString();
    // Its frames go to `sonde symbolize` as a stall's samples do.
    const QJsonObject samples = CrashReport::asSamples(*report, QStringLiteral("crash"));
    EXPECT_EQ(samples.value(QStringLiteral("samples"))
                      .toArray()
                      .first()
                      .toObject()
                      .value(QStringLiteral("frames"))
                      .toArray()
                      .size(),
              report->frames.size());
    removeLeftovers(n);
}

TEST(CrashRecord, ASignalThatIsSentEndsTheApplication)
{
    // kill -SEGV: returning from the handler doesn't bring it back, as it does a fault.
    const QString n = uniqueName(QStringLiteral("sent"));
    EXPECT_TRUE(crashChild(n, { QStringLiteral("sent") }));
    EXPECT_TRUE(CrashReport::read(CrashReport::path(socketPath(n))));
    removeLeftovers(n);
}

TEST(CrashRecord, TheApplicationsOwnHandlerStillRuns)
{
    // Sonde's handler hands the signal on to the one installed before it (KCrash's).
    const QString n = uniqueName(QStringLiteral("chain"));
    const QString chained = QDir::tempPath() + u'/' + n + QStringLiteral(".chained");
    ASSERT_TRUE(crashChild(n, { QStringLiteral("chain"), chained }));
    EXPECT_EQ(CrashReport::read(CrashReport::path(socketPath(n))).has_value(), kRecordsHandled);
    EXPECT_TRUE(QFile::exists(chained));
    QFile::remove(chained);
    removeLeftovers(n);
}

TEST(CrashRecord, AFaultTheApplicationRepairsLeavesNoRecord)
{
    // The review of 1.21.0: a language runtime handles some faults and goes on.
    const QString n = uniqueName(QStringLiteral("repair"));
    QProcess child;
    child.setProcessChannelMode(QProcess::ForwardedChannels);
    child.start(QStringLiteral(SONDE_CRASH_CHILD), { n, QStringLiteral("repair") });
    ASSERT_TRUE(child.waitForFinished(30'000));
    EXPECT_EQ(child.exitStatus(), QProcess::NormalExit);
    EXPECT_EQ(child.exitCode(), 0);
    EXPECT_FALSE(QFile::exists(CrashReport::path(socketPath(n))));
    removeLeftovers(n);
}

TEST(CrashRecord, AHandlerForOneSignalRunsOnceAndTheRecordStays)
{
    // A crash logger installed with SA_RESETHAND returns, and the fault ends the process.
    const QString n = uniqueName(QStringLiteral("once"));
    const QString chained = QDir::tempPath() + u'/' + n + QStringLiteral(".chained");
    ASSERT_TRUE(crashChild(n, { QStringLiteral("once"), chained }));
    EXPECT_EQ(CrashReport::read(CrashReport::path(socketPath(n))).has_value(), kRecordsHandled);
    QFile f(chained);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_EQ(f.readAll(), "once\n");
    f.remove();
    removeLeftovers(n);
}

namespace {

/// @brief Where process @p pid is stuck, from gdb, for a failure's message; says so when
///        there is no gdb.
QByteArray stackOf(qint64 pid)
{
    QProcess gdb;
    gdb.start(QStringLiteral("gdb"),
              { QStringLiteral("-p"), QString::number(pid), QStringLiteral("-batch"),
                QStringLiteral("-ex"), QStringLiteral("thread apply all bt 40") });
    if (!gdb.waitForStarted(5000))
        return "\n(no gdb, so no stack of the process)\n";
    if (!gdb.waitForFinished(30'000)) {
        gdb.kill();
        (void)gdb.waitForFinished(5000);
        return "\n(gdb didn't finish)\n";
    }
    return "\n--- gdb, where it is stuck:\n" + gdb.readAllStandardOutput()
            + gdb.readAllStandardError();
}

/// @brief The lines of Linux's /proc file @p path that start with one of @p keys, or nothing
///        where there is no such file (macOS).
QByteArray procLines(const QString &path, const QStringList &keys)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return "(none)";
    }
    // A /proc file has no size, so it is read whole rather than line by line.
    QByteArray out;
    for (const QByteArray &line : file.readAll().split('\n')) {
        for (const QString &k : keys) {
            if (line.startsWith(k.toLatin1())) {
                out += "  " + line.trimmed() + "\n";
            }
        }
    }
    return out.isEmpty() ? QByteArray("(none)") : out;
}

/// @brief Whether signal bit @p bit (signal number minus one) is set in the hex mask @p value
///        of a /proc status line.
bool maskHas(const QByteArray &value, int bit)
{
    bool ok = false;
    const qulonglong mask = value.trimmed().toULongLong(&ok, 16);
    return ok && ((mask >> static_cast<unsigned>(bit)) & 1U) != 0;
}

/// @brief Whether each thread of this process blocks SIGCHLD, one line per thread.
QByteArray threadSigchld()
{
    QByteArray out;
    const QDir tasks(QStringLiteral("/proc/self/task"));
    for (const QString &tid : tasks.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile file(QStringLiteral("/proc/self/task/%1/status").arg(tid));
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        for (const QByteArray &line : file.readAll().split('\n')) {
            if (line.startsWith("SigBlk:")) {
                const bool blocked = maskHas(line.mid(7), 16); // SIGCHLD is 17
                out += "    thread " + tid.toLatin1() + ": SIGCHLD "
                        + (blocked ? "blocked" : "not blocked") + "\n";
            }
        }
    }
    return out;
}

#  if defined(Q_OS_LINUX)
/// @brief How many pidfds this process holds, and whether the one for the child @p pid is
///        readable: the kernel makes it readable when the child exits, which is what Qt waits on.
QByteArray pidfdState(qint64 pid)
{
    int count = 0;
    QByteArray forChild = "none for this pid";
    const QDir fds(QStringLiteral("/proc/self/fd"));
    for (const QString &entry : fds.entryList(QDir::NoDotAndDotDot)) {
        const QString link = QFile::symLinkTarget(QStringLiteral("/proc/self/fd/%1").arg(entry));
        if (!link.contains(QStringLiteral("pidfd"))) {
            continue;
        }
        ++count;
        QFile info(QStringLiteral("/proc/self/fdinfo/%1").arg(entry));
        if (!info.open(QIODevice::ReadOnly)) {
            continue;
        }
        for (const QByteArray &line : info.readAll().split('\n')) {
            if (line.startsWith("Pid:") && line.mid(4).trimmed().toLongLong() == pid) {
                pollfd fd{ };
                fd.fd = entry.toInt();
                fd.events = POLLIN;
                const int ready = ::poll(&fd, 1, 0);
                const bool readable =
                        (static_cast<unsigned>(fd.revents) & static_cast<unsigned>(POLLIN)) != 0;
                forChild = "fd " + entry.toLatin1() + ": poll returned " + QByteArray::number(ready)
                        + (readable ? ", readable (the exit is reported)" : ", not readable");
            }
        }
    }
    return "  pidfds open in the test process: " + QByteArray::number(count)
            + "; for the child: " + forChild + "\n";
}
#  endif

/// @brief What the test and the system say about @p child when it hasn't ended: Qt's state,
///        the system's state of its pid (Z is a zombie, no line means gone), the bytes still
///        unread on its output, on Linux what the child waits in, the signal masks of the child
///        and of this process, and whether this process can reap the child now.
QByteArray processProbe(const QProcess &child)
{
    const qint64 pid = child.processId();
    const QString proc = QStringLiteral("/proc/%1/").arg(pid);
    const QStringList sigKeys{ QStringLiteral("State:"), QStringLiteral("SigBlk:"),
                               QStringLiteral("SigIgn:"), QStringLiteral("SigCgt:") };
    QByteArray wchan = "(none)";
    if (QFile wf(proc + QStringLiteral("wchan")); wf.open(QIODevice::ReadOnly)) {
        wchan = wf.readAll().trimmed();
    }
    QProcess ps;
    ps.start(QStringLiteral("ps"),
             { QStringLiteral("-o"), QStringLiteral("pid=,stat=,ppid=,comm="), QStringLiteral("-p"),
               QString::number(pid) });
    QByteArray psLine = "(ps didn't run)";
    if (ps.waitForStarted(5000) && ps.waitForFinished(5000)) {
        psLine = ps.readAllStandardOutput().trimmed();
    }
    if (psLine.isEmpty()) {
        psLine = "(no such process)";
    }
    const QByteArray qtState =
            QMetaEnum::fromType<QProcess::ProcessState>().valueToKey(child.state());
    QByteArray out = "\n--- probe: Qt state " + qtState + ", bytes unread "
            + QByteArray::number(child.bytesAvailable()) + ", ps: " + psLine + "\n" + "  child "
            + QByteArray::number(pid) + ": wchan " + wchan + "\n"
            + procLines(proc + QStringLiteral("status"), sigKeys) + "  test process (this one):\n"
            + procLines(QStringLiteral("/proc/self/status"), sigKeys);
    // SIGCHLD is 17, bit 16 of the mask.
    QFile self(QStringLiteral("/proc/self/status"));
    if (self.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : self.readAll().split('\n')) {
            if (line.startsWith("SigCgt:")) {
                out += QByteArray("  test process catches SIGCHLD: ")
                        + (maskHas(line.mid(7), 16) ? "yes" : "no") + "\n";
            }
        }
    }
    out += "  threads of the test process:\n" + threadSigchld();
#  ifdef Q_OS_UNIX
#    if defined(Q_OS_LINUX)
    out += pidfdState(pid);
#    endif
    // Last: this may reap the child, which the lines above must not depend on.
    int status = 0;
    const pid_t reaped = ::waitpid(static_cast<pid_t>(pid), &status, WNOHANG);
    out += "  waitpid(WNOHANG) from the test process: returned " + QByteArray::number(reaped)
            + (reaped == static_cast<pid_t>(pid) ? ", status " + QByteArray::number(status)
                                                 : QByteArray())
            + "\n";
#  endif
    return out + "\n";
}

/// @brief How a run of the crashing program with handlers of its own ended.
struct OrderedRun
{
    QByteArray called; ///< The handlers called, in turn.
    int code = -1; ///< Its exit code, or its signal.
    bool crashed = false; ///< Whether a signal ended it.
    bool recorded = false; ///< Whether it left a crash record.
    QString status; ///< How it ended, in words, for a failure's message.
    QByteArray output; ///< What it wrote to its output and error, for a failure's message.
};

/// @brief What a run did, for a failure's message: how it ended, what it called and what it
///        wrote.
std::string describe(const OrderedRun &run)
{
    return "status: " + run.status.toStdString() + "\ncalled: " + run.called.toStdString()
            + "\nrecorded: " + (run.recorded ? "yes" : "no") + "\noutput:\n"
            + run.output.toStdString();
}

#  ifdef Q_OS_UNIX
/// @brief How the wait for a child ended.
struct ChildEnd
{
    bool ended = false; ///< Whether it ended in time.
    bool byQt = true; ///< Whether Qt reported the end; if not, @c status is waitpid's.
    int status = 0; ///< waitpid's status, when Qt didn't report the end.
};

/// @brief Waits for @p child to end, for at most @p ms. Qt's report is used where it comes. Where
///        the system says the child has exited and Qt hasn't said so, the child is reaped here
///        and its status read from waitpid.
ChildEnd waitForChild(QProcess &child, int ms)
{
    const auto pid = static_cast<pid_t>(child.processId());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        if (child.waitForFinished(10)) {
            return { true, true, 0 };
        }
        // Whether it has exited, without reaping it: Qt may still do that.
        siginfo_t info{ };
        if (::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0
            && info.si_pid == pid) {
            int status = 0;
            if (::waitpid(pid, &status, 0) == pid) {
                return { true, false, status };
            }
            // Qt reaped it between the two calls, so its report comes.
            return { child.waitForFinished(5000), true, 0 };
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return { };
        }
    }
}
#  endif

/// @brief Runs the crashing program with `order` and @p how, with the record or without.
OrderedRun runOrdered(const QStringList &how, bool record)
{
    const QTemporaryDir dir;
    const QString n = uniqueName(QStringLiteral("order"));
    const QString file = dir.filePath(QStringLiteral("called"));
    QProcess child;
    child.setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("SONDE_CRASH_RECORD"));
    if (!record)
        env.insert(QStringLiteral("SONDE_CRASH_RECORD"), QStringLiteral("0"));
    // An event loop in a signal handler isn't safe, as ThreadSanitizer says; it is what is tested.
    if (how.contains(QStringLiteral("spins")))
        env.insert(QStringLiteral("TSAN_OPTIONS"), QStringLiteral("report_signal_unsafe=0"));
    child.setProcessEnvironment(env);
    child.start(QStringLiteral(SONDE_CRASH_CHILD),
                QStringList{ n, QStringLiteral("order") } + how + QStringList{ file });
#  ifdef Q_OS_UNIX
    // Qt may not report this child's exit, though the system has (the probe saw its pidfd
    // readable), so the wait also asks the system.
    const ChildEnd end = waitForChild(child, 30'000);
    const bool finished = end.ended;
#  else
    const bool finished = child.waitForFinished(30'000);
#  endif
    EXPECT_TRUE(finished);
    OrderedRun run;
    if (!finished) {
        // Read what it wrote and where it is, then end it: the failure shows both.
        // The probe first: reading the output empties it.
        run.output = processProbe(child) + child.readAll() + stackOf(child.processId());
        child.kill();
#  ifdef Q_OS_UNIX
        (void)waitForChild(child, 5000);
#  else
        (void)child.waitForFinished(5000);
#  endif
        run.status = QStringLiteral("still running after 30 s; killed");
        run.code = child.exitCode();
    } else {
        run.output = child.readAll();
        run.crashed = child.exitStatus() == QProcess::CrashExit;
        run.code = child.exitCode();
#  ifdef Q_OS_UNIX
        if (!end.byQt) {
            run.crashed = WIFSIGNALED(end.status);
            run.code = run.crashed ? WTERMSIG(end.status) : WEXITSTATUS(end.status);
            run.output += "\n(Qt didn't report this exit; its status is waitpid's)\n";
        }
#  endif
        run.status = run.crashed ? QStringLiteral("ended by a signal, code %1").arg(run.code)
                                 : QStringLiteral("exited with code %1").arg(run.code);
    }
    run.called = contents(file);
    run.recorded = CrashReport::read(CrashReport::path(socketPath(n))).has_value();
    removeLeftovers(n);
    return run;
}

/// @brief Whether a crash with these arguments of `order` reaches a handler of Sonde's.
bool sondeSees(const QString &where, const QString &earlier, const QString &own,
               const QString &when)
{
    const bool after = where == QLatin1String("after");
    // Hands on to nothing.
    const bool ends = own == QLatin1String("ends") || own == QLatin1String("nests");
    if constexpr (!kRecordsHandled) {
        return !ends && earlier == QLatin1String("none") && (after || own == QLatin1String("none"));
    }
    // Over Sonde's until the event loop runs, it hides the crash; one installed before
    // Sonde's takes that out as it is removed.
    return after ? !ends || when == QLatin1String("loop") : own != QLatin1String("removed");
}

} // namespace

/// @brief Design 0155: where the later handler is installed, what the earlier does, and when
///        the crash comes.
class CrashOrder
    : public testing::TestWithParam<std::tuple<const char *, const char *, const char *>>
{
};

TEST_P(CrashOrder, IsTheOneWithoutSondeAndTheCrashIsRecorded)
{
    const QString where = QString::fromLatin1(std::get<0>(GetParam()));
    const QString earlier = QString::fromLatin1(std::get<1>(GetParam()));
    const QString when = QString::fromLatin1(std::get<2>(GetParam()));
    for (const char *const does :
         { "none", "repairs", "restores", "restoresAndRaises", "ends", "calls", "nests", "removed",
           "signalsAndRaises", "signalsAndCalls" }) {
        const QString own = QString::fromLatin1(does);
        SCOPED_TRACE(does);
        const OrderedRun without = runOrdered({ where, earlier, own, when }, false);
        const OrderedRun with = runOrdered({ where, earlier, own, when }, true);
        EXPECT_EQ(with.called, without.called) << "with:\n"
                                               << describe(with) << "\nwithout:\n"
                                               << describe(without);
        EXPECT_EQ(with.code, without.code) << "with:\n"
                                           << describe(with) << "\nwithout:\n"
                                           << describe(without);
        EXPECT_EQ(with.crashed, without.crashed) << "with:\n"
                                                 << describe(with) << "\nwithout:\n"
                                                 << describe(without);
        EXPECT_FALSE(without.recorded) << describe(without);
        // One that jumps out of a fault doesn't say that the application goes on.
        if (earlier != QLatin1String("jumps")) {
            EXPECT_EQ(with.recorded, with.crashed && sondeSees(where, earlier, own, when))
                    << describe(with);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(All, CrashOrder,
                         testing::Combine(testing::Values("before", "after"),
                                          testing::Values("none", "ends", "repairs", "jumps"),
                                          testing::Values("start", "loop", "both")),
                         [](const auto &tested) {
                             return std::string(std::get<0>(tested.param)) + "_"
                                     + std::get<1>(tested.param) + "_" + std::get<2>(tested.param);
                         });

TEST(CrashRecord, AHandlerInstalledAgainOverSondesEndsTheProcess)
{
    // Installed before Sonde's and again after, it has only Sonde's to hand on to.
    for (const char *const does : { "restores", "restoresAndRaises", "calls", "signalsAndRaises",
                                    "signalsAndCalls", "ends", "repairs" }) {
        for (const char *const when : { "start", "loop" }) {
            SCOPED_TRACE(does);
            SCOPED_TRACE(when);
            const QStringList how{ QStringLiteral("twice"), QStringLiteral("none"),
                                   QString::fromLatin1(does), QString::fromLatin1(when) };
            const OrderedRun without = runOrdered(how, false);
            const OrderedRun with = runOrdered(how, true);
            EXPECT_EQ(with.code, without.code);
            EXPECT_EQ(with.crashed, without.crashed);
            EXPECT_TRUE(with.called.startsWith("own\n"));
            EXPECT_EQ(with.recorded,
                      with.crashed && kRecordsHandled
                              && !(how.contains(QStringLiteral("ends"))
                                   && how.contains(QStringLiteral("start"))));
        }
    }
}

TEST(CrashRecord, AnIgnoredSignalUnderTheApplicationsHandlerEndsTheProcess)
{
    // Its handler calls the one before it: Linux ends a fault that is ignored. macOS repeats it
    // for ever, without Sonde too.
    if constexpr (kRecordsHandled) {
        const OrderedRun run =
                runOrdered({ QStringLiteral("after"), QStringLiteral("ignored"),
                             QStringLiteral("signalsAndCalls"), QStringLiteral("loop") },
                           true);
        EXPECT_TRUE(run.crashed) << run.code;
        EXPECT_TRUE(run.recorded);
    }
}

TEST(CrashRecord, AHandlerThatOnlyReturnsToItsCallerLeavesTheRecord)
{
    // The application's calls the one before it, which logs and returns, and then ends.
    if constexpr (kRecordsHandled) {
        const OrderedRun run =
                runOrdered({ QStringLiteral("after"), QStringLiteral("logs"),
                             QStringLiteral("callsAndEnds"), QStringLiteral("loop") },
                           true);
        EXPECT_EQ(run.called, "own\nearlier\n");
        EXPECT_TRUE(run.crashed);
        EXPECT_TRUE(run.recorded);
    }
}

TEST(CrashRecord, AHandlerThatRunsAnEventLoopLeavesTheRecord)
{
    // A crash dialog: the event loop's turn is no sign that the application goes on.
    const OrderedRun run = runOrdered({ QStringLiteral("before"), QStringLiteral("spins"),
                                        QStringLiteral("none"), QStringLiteral("start") },
                                      true);
    EXPECT_EQ(run.called, "earlier\n");
    EXPECT_EQ(run.code, 1);
    EXPECT_EQ(run.recorded, kRecordsHandled);
}

TEST(CrashRecord, ThreadsThatCrashTogetherLeaveOneRecordAndTheProcessEnds)
{
    // Each thread hands its own signal on, whatever the others' handlers have put in place.
    for (const char *const does : { "none", "restores", "restoresAndRaises", "calls" }) {
        SCOPED_TRACE(does);
        const OrderedRun run = runOrdered({ QStringLiteral("after"), QStringLiteral("none"),
                                            QString::fromLatin1(does), QStringLiteral("threads") },
                                          true);
        EXPECT_TRUE(run.crashed) << run.code;
        EXPECT_TRUE(run.recorded);
    }
}

TEST(CrashRecord, ADefaultActionWithAFlagEndsTheApplication)
{
    // SIG_DFL with SA_SIGINFO, as a parent or a sanitizer may leave it: nothing to call.
    const QString n = uniqueName(QStringLiteral("flagged"));
    ASSERT_TRUE(crashChild(n, { QStringLiteral("flagged") }));
    EXPECT_TRUE(CrashReport::read(CrashReport::path(socketPath(n))));
    removeLeftovers(n);
}

#  if defined(SONDE_EH_UNWIND)
namespace {

/// @brief The file name of the module of frame @p i of @p report, or empty.
QString moduleOf(const CrashReport::Report &report, int i)
{
    const int m = report.frameModules.value(i, -1);
    return m < 0 ? QString() : QFileInfo(report.modules.at(m).path).fileName();
}

/// @brief The crashing program's file name.
QString childName()
{
    return QFileInfo(QStringLiteral(SONDE_CRASH_CHILD)).fileName();
}

} // namespace

TEST(CrashRecord, TheFramesAreTheOnesBacktraceGives)
{
    // Design 0147: unwound afterwards, from the record and the modules' files.
    const QString n = uniqueName(QStringLiteral("frames"));
    const QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("backtrace"));
    ASSERT_TRUE(crashChild(n, { QStringLiteral("frames"), file }));
    const auto report = CrashReport::read(CrashReport::path(socketPath(n)));
    ASSERT_TRUE(report);
    EXPECT_TRUE(report->missing.isEmpty()) << report->missing.toStdString();
    EXPECT_FALSE(report->gaveUp);
    const QByteArray bytes = contents(file);
    QList<quint64> expected(bytes.size() / static_cast<qsizetype>(sizeof(quint64)));
    std::memcpy(expected.data(), bytes.constData(),
                static_cast<std::size_t>(expected.size()) * sizeof(quint64));
    // backtrace() begins in the handler: the thread's own frames are from where it stopped.
    const qsizetype from = expected.indexOf(report->frames.first());
    ASSERT_GE(from, 0);
    ASSERT_GT(report->frames.size(), 5);
    EXPECT_EQ(report->frames, expected.mid(from));
    removeLeftovers(n);
}

TEST(CrashRecord, TheFramesReplaceTheStackOnceRead)
{
    // Design 0147: a rebuild after the first message then loses nothing.
    const QString n = uniqueName(QStringLiteral("kept"));
    ASSERT_TRUE(crashChild(n));
    const QString record = CrashReport::path(socketPath(n));
    EXPECT_TRUE(contents(record).contains("\nstack 0x"));
    const auto first = CrashReport::read(record);
    ASSERT_TRUE(first);
    EXPECT_TRUE(first->unwound);
    EXPECT_FALSE(contents(record).contains("\nstack 0x"));
    EXPECT_FALSE(contents(record).contains("\nreg "));
    const auto second = CrashReport::read(record);
    ASSERT_TRUE(second);
    EXPECT_FALSE(second->unwound);
    EXPECT_EQ(second->frames, first->frames);
    EXPECT_EQ(second->frameModules, first->frameModules);
    EXPECT_EQ(second->pid, first->pid);
    EXPECT_EQ(second->time, first->time);
    removeLeftovers(n);
}

TEST(CrashRecord, ABrokenStackIsRecordedAndTheHandlerRuns)
{
    for (const QString &how : { QStringLiteral("overflow"), QStringLiteral("badstack"),
                                QStringLiteral("smash"), QStringLiteral("null") }) {
        const QString n = uniqueName(how);
        const QTemporaryDir dir;
        const QString chained = dir.filePath(QStringLiteral("chained"));
        ASSERT_TRUE(crashChild(n, { how, chained })) << how.toStdString();
        EXPECT_TRUE(QFile::exists(chained)) << how.toStdString();
        const auto report = CrashReport::read(CrashReport::path(socketPath(n)));
        ASSERT_TRUE(report) << how.toStdString();
        EXPECT_TRUE(report->complete) << how.toStdString();
        ASSERT_FALSE(report->frames.isEmpty()) << how.toStdString();
        if (how == QLatin1String("null")) {
            // The caller, whose return address is all there is of the call.
            EXPECT_EQ(report->frames.first(), 0U);
            EXPECT_EQ(moduleOf(*report, 1), childName());
            EXPECT_GT(report->frames.size(), 5);
            EXPECT_FALSE(report->gaveUp);
        } else {
            EXPECT_EQ(moduleOf(*report, 0), childName()) << how.toStdString();
        }
        if (how == QLatin1String("overflow")) {
            // As many frames as are kept, all of the function that calls itself.
            EXPECT_EQ(report->frames.size(), 64);
            EXPECT_EQ(moduleOf(*report, 63), childName());
        }
        if (how == QLatin1String("badstack")) {
            EXPECT_EQ(report->frames.size(), 1);
        }
        if (how == QLatin1String("smash")) {
            EXPECT_LT(report->frames.size(), 5);
            EXPECT_TRUE(CrashReport::endedNote(n).contains(QStringLiteral("too damaged")))
                    << CrashReport::endedNote(n).toStdString();
        }
        removeLeftovers(n);
    }
}

TEST(CrashRecord, HasNoneOfTheTextOnTheStack)
{
    // Design 0147, D2: a stack holds what the application worked on.
    const QString n = uniqueName(QStringLiteral("text"));
    const QTemporaryDir dir;
    ASSERT_TRUE(crashChild(n, { QStringLiteral("text"), dir.filePath(QStringLiteral("chained")) }));
    const QByteArray record = contents(CrashReport::path(socketPath(n)));
    ASSERT_TRUE(record.contains("\nstack 0x"));
    const QByteArray text = "correct horse battery staple, correct horse battery staple";
    EXPECT_FALSE(record.contains("horse"));
    for (qsizetype i = 0; i + 8 <= text.size(); ++i) {
        quint64 word = 0;
        std::memcpy(&word, text.constData() + i, sizeof word);
        EXPECT_FALSE(record.contains(QByteArray::number(word, 16))) << i;
    }
    removeLeftovers(n);
}

TEST(CrashRecord, AReplacedFileGivesNoWrongFrames)
{
    // Design 0147: its unwind tables are of another build.
    const QString n = uniqueName(QStringLiteral("replaced"));
    const QTemporaryDir dir;
    const QString program = dir.filePath(QStringLiteral("child"));
    ASSERT_TRUE(QFile::copy(QStringLiteral(SONDE_CRASH_CHILD), program));
    ASSERT_TRUE(runToCrash(program, { n }, { }));
    const QString path = CrashReport::path(socketPath(n));
    const QByteArray record = contents(path);
    const auto before = CrashReport::parse(record);
    ASSERT_TRUE(before);
    ASSERT_TRUE(before->missing.isEmpty()) << before->missing.toStdString();
    // Both files exist at once, so that they can't have the same inode.
    const QString other = dir.filePath(QStringLiteral("other"));
    ASSERT_TRUE(QFile::copy(QStringLiteral(SONDE_CRASH_CHILD), other));
    ASSERT_EQ(std::rename(qPrintable(other), qPrintable(program)), 0);
    const auto after = CrashReport::read(path);
    ASSERT_TRUE(after);
    EXPECT_EQ(QFileInfo(after->missing).fileName(), QStringLiteral("child"));
    // Only where it stopped: by the frame pointer, optimised code would give wrong ones.
    EXPECT_GT(before->frames.size(), 5);
    EXPECT_EQ(after->frames, before->frames.first(1));
    // Said, and left for a reader that has the file.
    EXPECT_TRUE(CrashReport::endedNote(n).contains(QStringLiteral("can't be followed further")))
            << CrashReport::endedNote(n).toStdString();
    EXPECT_EQ(contents(path), record);
    removeLeftovers(n);
}

TEST(CrashRecord, ACutOrDamagedRecordIsRead)
{
    const QString n = uniqueName(QStringLiteral("damaged"));
    ASSERT_TRUE(crashChild(n));
    const QByteArray record = contents(CrashReport::path(socketPath(n)));
    removeLeftovers(n);
    const auto whole = CrashReport::parse(record);
    ASSERT_TRUE(whole);
    EXPECT_TRUE(whole->complete);
    for (qsizetype size = record.size() - 3; size > 0; size -= record.size() / 40) {
        const auto cut = CrashReport::parse(record.left(size));
        if (cut) {
            EXPECT_FALSE(cut->complete);
            EXPECT_LE(cut->frames.size(), 64);
        }
    }
    // NOLINTNEXTLINE(cert-msc32-c, cert-msc51-cpp, bugprone-random-generator-seed): repeatable
    std::mt19937_64 random(147);
    constexpr std::string_view kCharacters = "0123456789abcdef \n";
    const qsizetype stackAt = record.indexOf("\nreg ");
    ASSERT_GT(stackAt, 0);
    for (int round = 0; round < 100; ++round) {
        QByteArray damaged = record;
        for (int i = 0; i < 50; ++i) {
            const auto at = stackAt
                    + static_cast<qsizetype>(random()
                                             % static_cast<quint64>(record.size() - stackAt));
            damaged.data()[at] = kCharacters.at(random() % kCharacters.size());
        }
        const auto report = CrashReport::parse(damaged);
        ASSERT_TRUE(report);
        EXPECT_GE(report->frames.size(), 1);
        EXPECT_LE(report->frames.size(), 64);
    }
}

namespace {

/// @brief The first executable segment of the ELF file @p file.
Elf64_Phdr codeOf(const QByteArray &file)
{
    Elf64_Ehdr elf{ };
    std::memcpy(&elf, file.constData(), sizeof elf);
    const QByteArray segments = file.mid(static_cast<qsizetype>(elf.e_phoff));
    for (qsizetype i = 0; i < elf.e_phnum; ++i) {
        Elf64_Phdr segment{ };
        constexpr auto kSize = static_cast<qsizetype>(sizeof segment);
        std::memcpy(&segment, segments.mid(i * kSize, kSize).constData(), sizeof segment);
        if (segment.p_type == PT_LOAD && (segment.p_flags & static_cast<Elf64_Word>(PF_X)) != 0)
            return segment;
    }
    return { };
}

/// @brief Changes @p count of the first @p within bytes of @p bytes.
void damage(QByteArray &bytes, int count, qsizetype within, std::mt19937_64 &random)
{
    for (int i = 0; i < count; ++i) {
        const auto at = static_cast<qsizetype>(random() % static_cast<quint64>(within));
        bytes.replace(at, 1, QByteArray(1, static_cast<char>(random())));
    }
}

/// @brief Steps once from places all over the code @p code with @p module's tables.
/// @return How many of them the tables cover.
int stepEverywhere(const Detail::EhUnwind::Module &module, const Elf64_Phdr &code, quint64 base)
{
    const std::array<quintptr, 64> words{ };
    int found = 0;
    for (quint64 pc = code.p_offset; pc < code.p_offset + code.p_filesz; pc += 64) {
        Detail::EhUnwind::Entry entry;
        const quint64 lookup = base + pc + module.shift;
        if (!Detail::EhUnwind::findFde(module, lookup, entry))
            continue;
        ++found;
        Detail::EhUnwind::Frame frame;
        frame.known.fill(true);
        Detail::EhUnwind::stepWithTables(
                entry, lookup,
                { 0, reinterpret_cast<const unsigned char *>(words.data()), sizeof words }, frame);
    }
    return found;
}

} // namespace

TEST(CrashRecord, ADamagedFileHasNoTablesOrHarmlessOnes)
{
    // The files are untrusted, as the record is: each round reads the program's, damaged.
    const QByteArray whole = contents(QStringLiteral(SONDE_CRASH_CHILD));
    ASSERT_GT(whole.size(), static_cast<qsizetype>(sizeof(Elf64_Ehdr)));
    const Elf64_Phdr code = codeOf(whole);
    ASSERT_NE(code.p_filesz, 0U);
    constexpr quint64 kBase = 0x7f0000000000;
    // NOLINTNEXTLINE(cert-msc32-c, cert-msc51-cpp, bugprone-random-generator-seed): repeatable
    std::mt19937_64 random(1470);
    int read = 0;
    for (int round = 0; round < 60; ++round) {
        QByteArray bytes = whole;
        if (round % 2 == 1) {
            damage(bytes, 2000, bytes.size(), random);
        } else if (round > 0) {
            damage(bytes, 4, 1024, random); // the headers
        }
        if (round % 5 == 4)
            bytes.truncate(static_cast<qsizetype>(random() % static_cast<quint64>(bytes.size())));
        QBuffer file(&bytes);
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        CrashReport::Detail::Tables tables;
        if (!CrashReport::Detail::readTables(file, kBase + code.p_offset, code.p_offset, tables))
            continue;
        ++read;
        const int found = stepEverywhere(tables.module, code, kBase);
        EXPECT_TRUE(round > 0 || found > 0);
    }
    EXPECT_GT(read, 1);
}
#  endif

TEST(CrashRecord, IsStillMadeAfterTheServerMoves)
{
    // The review of 1.21.0: the first socket's end took the handler with it.
    const QString n = uniqueName(QStringLiteral("moved"));
    ASSERT_TRUE(crashChild(n, { QStringLiteral("moved") }));
    const auto report = CrashReport::read(CrashReport::path(socketPath(n)));
    ASSERT_TRUE(report);
    EXPECT_EQ(report->signal, SIGSEGV);
    EXPECT_FALSE(QFile::exists(CrashReport::path(socketPath(n + QStringLiteral("-old")))));
    removeLeftovers(n);
}

TEST(CrashRecord, IsNotWrittenThroughALink)
{
    // The review of 1.21.0: the name can be guessed, and /tmp is shared. The program
    // makes the link as it crashes, since a new copy removes one that is there.
    const QString n = uniqueName(QStringLiteral("link"));
    const QString record = CrashReport::path(socketPath(n));
    const QTemporaryDir other;
    const QString victim = other.filePath(QStringLiteral("victim"));
    {
        QFile f(victim);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("kept");
    }
    ASSERT_TRUE(crashChild(n, { QStringLiteral("link"), victim, record }));
    EXPECT_TRUE(CrashReport::read(record));
    EXPECT_FALSE(QFileInfo(record).isSymLink());
    QFile f(victim);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_EQ(f.readAll(), "kept");
    removeLeftovers(n);
}

TEST(CrashRecord, NamesTheMappingTheCrashWasIn)
{
    // The review of 1.21.0: the file may be mapped again, to be read; and a link register's
    // address isn't said to be a caller.
    const auto report = CrashReport::parse(
            "sonde-crash 1\npid 7\nsignal 11\ntime 1\nframe 0x5010\nlr 0x5020\nframe 0x5030\n"
            "maps\n"
            "1000-2000 r--p 00000000 08:01 1 /bin/app\n"
            "5000-6000 r-xp 00004000 08:01 1 /bin/app\n"
            "9000-a000 r--p 00000000 08:01 1 /bin/app\n"
            "b000-c000 r-xp 00000000 00:00 0\n");
    ASSERT_TRUE(report);
    EXPECT_EQ(report->linkRegister, 1);
    ASSERT_EQ(report->frameModules.value(0, -1), 0);
    EXPECT_EQ(report->modules.first().base, 0x1000U);
    EXPECT_EQ(CrashReport::frameText(*report, 0), QStringLiteral("app+0x4010"));
    EXPECT_FALSE(CrashReport::parse("something else"));
}

#  if defined(SONDE_EH_UNWIND)
// The review of 1.25.0: lld doesn't pad segments, so a file's first page may be mapped twice.
TEST(CrashRecord, AFileWhoseCodeStartsInItsFirstPageIsLoadedWhereItsHeadersAre)
{
    Elf64_Ehdr header = { };
    std::memcpy(&header.e_ident, ELFMAG, SELFMAG);
    header.e_ident[EI_CLASS] = ELFCLASS64;
    header.e_ident[EI_DATA] = ELFDATA2LSB;
    header.e_phoff = sizeof header;
    header.e_phentsize = sizeof(Elf64_Phdr);
    header.e_phnum = 2;
    Elf64_Phdr readable = { };
    readable.p_type = PT_LOAD;
    readable.p_flags = PF_R;
    readable.p_filesz = 0xdd0;
    Elf64_Phdr code = readable;
    code.p_flags = PF_R | PF_X;
    code.p_offset = 0xdd0;
    code.p_vaddr = 0x1dd0;
    code.p_filesz = 0x2000;
    QTemporaryFile file;
    ASSERT_TRUE(file.open());
    for (const QByteArray &part :
         { QByteArray(reinterpret_cast<const char *>(&header), sizeof header),
           QByteArray(reinterpret_cast<const char *>(&readable), sizeof readable),
           QByteArray(reinterpret_cast<const char *>(&code), sizeof code) }) {
        ASSERT_EQ(file.write(part), part.size());
    }
    ASSERT_TRUE(file.flush());
    // Asked for first: Linux gives the file its name only then, which changes its ctime.
    const QByteArray name = QFile::encodeName(file.fileName());
    struct stat facts = { };
    ASSERT_EQ(::fstat(file.handle(), &facts), 0);
    const auto recordAt = [&](qint64 time) {
        const QByteArray inode = QByteArray::number(static_cast<qulonglong>(facts.st_ino));
        return "sonde-crash 1\npid 7\nsignal 11\ntime " + QByteArray::number(time)
                + "\nframe 0x103450\nmaps\n100000-101000 r--p 00000000 08:01 " + inode + ' ' + name
                + "\n101000-104000 r-xp 00000000 08:01 " + inode + ' ' + name + '\n';
    };
    const auto report = CrashReport::parse(recordAt(facts.st_ctime + 1));
    ASSERT_TRUE(report);
    ASSERT_EQ(report->modules.size(), 1);
    EXPECT_EQ(report->modules.first().base, 0x100000U);
    // Changed since: the file says nothing about the one that was mapped.
    const auto changed = CrashReport::parse(recordAt(facts.st_ctime - 1));
    ASSERT_TRUE(changed);
    EXPECT_EQ(changed->modules.first().base, 0x101000U);
}
#  endif

// Design 0153: the call that a crash cuts off is answered from the record.
TEST(CrashRecord, SaysWhyACallWasCutOff)
{
    const QString n = uniqueName(QStringLiteral("cutoff"));
    ASSERT_TRUE(crashChild(n));
    const qint64 pid = LocalName::markedPid(socketPath(n));
    const CrashReport::CutOff why = CrashReport::cutOff(n, pid);
    EXPECT_TRUE(why.crashed);
    EXPECT_TRUE(why.text.contains(QStringLiteral("crashed during this call: SIGSEGV")))
            << why.text.toStdString();
    EXPECT_FALSE(why.text.contains(QStringLiteral("still runs"))) << why.text.toStdString();
    EXPECT_TRUE(CrashReport::cutOff(n, -1).crashed);
    // Another process was connected: the record isn't of that one.
    EXPECT_TRUE(CrashReport::cutOff(n, pid + 1).text.isEmpty());
    // No record: it was killed, or turned the record off.
    QFile::remove(CrashReport::path(socketPath(n)));
    const CrashReport::CutOff ended = CrashReport::cutOff(n, pid);
    EXPECT_FALSE(ended.crashed);
    EXPECT_TRUE(ended.text.contains(QStringLiteral("no record of a crash")))
            << ended.text.toStdString();
    // It may have crashed all the same, as here.
    EXPECT_TRUE(ended.text.contains(QStringLiteral("or it crashed where Sonde couldn't record")))
            << ended.text.toStdString();
    removeLeftovers(n);
}

TEST(CrashRecord, SaysNothingOfAnApplicationThatRunsOrShutDown)
{
    const QString n = uniqueName(QStringLiteral("shutdown"));
    {
        Server s;
        ASSERT_TRUE(s.listenLocal(n));
        EXPECT_TRUE(CrashReport::cutOff(n, QCoreApplication::applicationPid(), 20).text.isEmpty());
    }
    EXPECT_TRUE(CrashReport::cutOff(n, QCoreApplication::applicationPid()).text.isEmpty());
}

// Until its parent asks how a process ended, its number still answers kill(pid, 0).
TEST(LocalName, AnEndedProcessNobodyAskedAboutIsNotAlive)
{
    const pid_t child = ::fork();
    if (child == 0)
        ::_exit(0);
    ASSERT_GT(child, 0);
    siginfo_t info = { };
    ASSERT_EQ(::waitid(P_PID, static_cast<id_t>(child), &info, WEXITED | WNOWAIT), 0);
    EXPECT_EQ(::kill(child, 0), 0);
    EXPECT_FALSE(LocalName::isAlive(child));
    EXPECT_EQ(::waitpid(child, nullptr, 0), child);
    EXPECT_FALSE(LocalName::isAlive(child));
    EXPECT_TRUE(LocalName::isAlive(::getpid()));
}

TEST(CrashRecord, TheLogSaysIt)
{
    // Design 0153, D3: a line on standard error, where people look first.
    const QTemporaryDir dir;
    const QString n = uniqueName(QStringLiteral("log"));
    const QString log = dir.filePath(QStringLiteral("log"));
    const auto run = [&](const QStringList &args, const QStringList &env = { }) {
        QFile::remove(log);
        EXPECT_TRUE(
                runToCrash(QStringLiteral(SONDE_CRASH_CHILD), QStringList{ n } + args, env, log));
        return QString::fromUtf8(contents(log));
    };
    const QString line = run({ });
    const QString record = CrashReport::path(socketPath(n));
    EXPECT_EQ(line.count(QStringLiteral("Sonde: the application crashed: SIG")), 1)
            << line.toStdString();
    if (2 * record.size() + 160 <= 512) {
        EXPECT_TRUE(line.contains(QStringLiteral("sonde symbolize ") + record))
                << line.toStdString();
    }
    EXPECT_FALSE(run({ }, { QStringLiteral("SONDE_CRASH_RECORD=0") })
                         .contains(QStringLiteral("Sonde: the application crashed")));
    if (kRecordsHandled) {
        const QString own =
                run({ QStringLiteral("chain"), dir.filePath(QStringLiteral("chained")) });
        EXPECT_TRUE(own.contains(QStringLiteral("its own handler takes next")))
                << own.toStdString();
    }
    removeLeftovers(n);
}

TEST(CrashRecord, TheLogHoldsNoCrashUpAndNoFileOfTheApplicationsIsWritten)
{
    const QTemporaryDir dir;
    const QString n = uniqueName(QStringLiteral("nolog"));
    ASSERT_TRUE(crashChild(n, { QStringLiteral("fullpipe") })); // it ends, in time
    EXPECT_TRUE(CrashReport::read(CrashReport::path(socketPath(n))));
    const QString data = dir.filePath(QStringLiteral("data"));
    ASSERT_TRUE(crashChild(n, { QStringLiteral("reused"), data }));
    EXPECT_TRUE(CrashReport::read(CrashReport::path(socketPath(n))));
    ASSERT_TRUE(QFile::exists(data));
    EXPECT_FALSE(contents(data).contains("Sonde:")) << contents(data).toStdString();
    removeLeftovers(n);
}

#  if defined(Q_OS_LINUX)
// A crash reporter in the application may close its files, then work on: the connection closes
// while the process still runs.
TEST(CrashRecord, SaysThatACrashHandlerIsStillAtWork)
{
    const QString n = uniqueName(QStringLiteral("lingers"));
    QProcess child;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("SONDE_CRASH_RECORD"));
    child.setProcessEnvironment(env);
    child.start(QStringLiteral(SONDE_CRASH_CHILD), { n, QStringLiteral("lingers") });
    ASSERT_TRUE(child.waitForStarted());
    const qint64 pid = child.processId();
    const auto connects = [&n] {
        QLocalSocket socket;
        socket.connectToServer(n);
        return socket.waitForConnected(100);
    };
    ASSERT_TRUE(waitUntil([&n] { return QFile::exists(CrashReport::path(socketPath(n))); }));
    ASSERT_TRUE(waitUntil([&connects] { return !connects(); }));
    const CrashReport::CutOff why = CrashReport::cutOff(n, pid);
    EXPECT_TRUE(why.crashed) << why.text.toStdString();
    EXPECT_TRUE(why.text.contains(QStringLiteral("still runs"))) << why.text.toStdString();
    child.kill();
    EXPECT_TRUE(child.waitForFinished());
    removeLeftovers(n);
}

#    if defined(SONDE_EH_UNWIND)
// Design 0153, D2: names, and the application's own function though it isn't exported.
TEST(CrashRecord, NamesTheFunctions)
{
    const QString n = uniqueName(QStringLiteral("names"));
    ASSERT_TRUE(crashChild(n));
    const QString note = CrashReport::endedNote(n);
    EXPECT_TRUE(note.contains(QStringLiteral("sondeCrashChildFaults() (") + childName() + u')'))
            << note.toStdString();
    // Qt's templates that call the slot are left out.
    EXPECT_FALSE(note.contains(QStringLiteral("QtPrivate::"))) << note.toStdString();
    EXPECT_FALSE(note.contains(childName() + QStringLiteral("+0x"))) << note.toStdString();
    removeLeftovers(n);
}

// The library's frames come first, then the application's nearest: here all but one are Qt's.
TEST(CrashRecord, ShowsTheApplicationsFunctionBelowTheLibraries)
{
    CrashReport::Report r;
    r.modules = { { QStringLiteral("/usr/lib64/libQt6Core.so.6"), 0x10000, 1 },
                  { QStringLiteral("/home/me/app"), 0x90000, 2 } };
    for (int i = 0; i < 8; ++i) {
        r.frames << 0x10010U + static_cast<quint64>(i);
        r.frameModules << 0;
    }
    r.frames << 0x90020U << 0x90030U;
    r.frameModules << 1 << 1;
    const QString text = CrashReport::whereText(r, QStringLiteral("/tmp/x.crash"));
    EXPECT_TRUE(text.contains(QStringLiteral("libQt6Core.so.6+0x14, …, in app+0x20, and on.")))
            << text.toStdString();
    // Sonde's own code isn't the application's.
    r.modules << CrashReport::Module{ QStringLiteral("/opt/x/libsonde-inject.so"), 0x70000, 3 };
    r.frames.insert(8, 0x70040U);
    r.frameModules.insert(8, 2);
    EXPECT_EQ(CrashReport::whereText(r, QStringLiteral("/tmp/x.crash")), text);
    EXPECT_TRUE(text.contains(QStringLiteral("`sonde symbolize /tmp/x.crash`")))
            << text.toStdString();
}

// An idle application has only library code on its stack, and what started the program: _start()
// is in the application's file, but isn't its own code.
TEST(CrashRecord, DoesNotTakeTheProgramsStartForItsOwnFunction)
{
    const quint64 entry = ::getauxval(AT_ENTRY); // _start(), in this test program
    Dl_info info = { };
    // NOLINTNEXTLINE(performance-no-int-to-ptr): the kernel gives it as a number
    ASSERT_NE(::dladdr(reinterpret_cast<const void *>(entry), &info), 0);
    const QString program = QCoreApplication::applicationFilePath();
    struct stat status = { };
    ASSERT_EQ(::stat(QFile::encodeName(program).constData(), &status), 0);
    CrashReport::Report r;
    r.time = QDateTime::currentDateTimeUtc();
    r.modules = { { QStringLiteral("/usr/lib64/libQt6Core.so.6"), 0x10000, 1 },
                  { program, reinterpret_cast<quint64>(info.dli_fbase), status.st_ino } };
    for (int i = 0; i < 8; ++i) {
        r.frames << 0x10010U + static_cast<quint64>(i);
        r.frameModules << 0;
    }
    r.frames << entry + 8;
    r.frameModules << 1;
    ASSERT_EQ(CrashReport::FrameNames(r).function(8), QStringLiteral("_start"));
    const QString text = CrashReport::whereText(r, QStringLiteral("/tmp/x.crash"));
    EXPECT_TRUE(text.contains(QStringLiteral("libQt6Core.so.6+0x14, and on.")))
            << text.toStdString();
}
#    endif
#  endif

TEST(CrashRecord, OffWithTheVariable)
{
    // SONDE_CRASH_RECORD=0: no handler, no record, and the note says less.
    const QString n = uniqueName(QStringLiteral("off"));
    ASSERT_TRUE(crashChild(n, { }, { QStringLiteral("SONDE_CRASH_RECORD=0") }));
    EXPECT_FALSE(QFile::exists(CrashReport::path(socketPath(n))));
    EXPECT_TRUE(CrashReport::endedNote(n).contains(QStringLiteral("ended without shutting")));
    removeLeftovers(n);
}

TEST(CrashRecord, ANewCopyRemovesTheOldRecord)
{
    // The record is of the copy that listened last: a new one removes it as it listens.
    const QString n = uniqueName(QStringLiteral("again"));
    ASSERT_TRUE(crashChild(n));
    ASSERT_TRUE(QFile::exists(CrashReport::path(socketPath(n))));
    {
        Server server;
        ASSERT_TRUE(server.listenLocal(n));
        EXPECT_FALSE(QFile::exists(CrashReport::path(socketPath(n))));
        EXPECT_TRUE(CrashReport::endedNote(n).isEmpty());
    }
    removeLeftovers(n);
}
#endif
