// Names from an ELF file's own symbol table, and which function caused an event (design 0150).

#include "elfsymbols_p.h"
#include "stackcapture_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>

#include <gtest/gtest.h>

using namespace Sonde;

namespace {

/// @brief A frame named @p name in module @p module.
QJsonObject frame(int module, const QString &name)
{
    return { { QStringLiteral("module"), module },
             { QStringLiteral("offset"), 4096 },
             { QStringLiteral("name"), name } };
}

/// @brief A module at @p path.
QJsonObject module(const QString &path)
{
    return { { QStringLiteral("name"), path.mid(path.lastIndexOf(u'/') + 1) },
             { QStringLiteral("path"), path } };
}

/// @brief The application, QtCore, a library the system has installed, and a Qt plugin.
QJsonArray someModules()
{
    return { module(QStringLiteral("/home/me/build/app")),
             module(QStringLiteral("/opt/Qt/lib/libQt6Core.so.6")),
             module(QStringLiteral("/usr/lib64/libappprivate.so.6")),
             module(QStringLiteral("/opt/Qt/plugins/platforms/libqxcb.so")) };
}

} // namespace

TEST(EventCause, TheApplicationsFunctionNearestTheTop)
{
    const QJsonArray frames{ frame(1, QStringLiteral("QObject::setObjectName(QString const&)")),
                             frame(0, QStringLiteral("QtPrivate::FunctorCall<int>::call(void**)")),
                             frame(0, QStringLiteral("Window::save()")),
                             frame(0, QStringLiteral("main")) };
    EXPECT_EQ(Detail::causeIn(frames, someModules()), 2);
}

// main() waits in the event loop under every click: it moved nothing.
TEST(EventCause, NothingBelowTheEventLoop)
{
    for (const QString &loop :
         { QStringLiteral("QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
           QStringLiteral("QEventDispatcherGlib::processEvents(QFlags<int>)"),
           QStringLiteral("QCoreApplication::processEvents(QFlags<int>)"),
           QStringLiteral("g_main_context_dispatch"), QStringLiteral("QEventLoop::exec"),
           QStringLiteral("QEventDispatcherWin32::processEvents") }) {
        const QJsonArray frames{ frame(1, QStringLiteral("QObject::event(QEvent*)")),
                                 frame(1, loop), frame(0, QStringLiteral("main")) };
        EXPECT_EQ(Detail::causeIn(frames, someModules()), -1) << loop.toStdString();
    }
}

TEST(EventCause, NotTheApplicationsNotifyNorAPlatformPlugin)
{
    const QJsonArray frames{ frame(3, QStringLiteral("QXcbWindow::handleFocusInEvent(int)")),
                             frame(0, QStringLiteral("MyApplication::notify(QObject*, QEvent*)")),
                             frame(0, QStringLiteral("Window::open()")) };
    EXPECT_EQ(Detail::causeIn(frames, someModules()), 2);
}

// DbgHelp's names, on Windows: no parameters, and a space in "`anonymous namespace'".
TEST(EventCause, NamesAsDbgHelpWritesThem)
{
    const QJsonObject tool = frame(0, QStringLiteral("Sonde::`anonymous namespace'::clickAt"));
    const QJsonObject own = frame(0, QStringLiteral("`anonymous namespace'::Form::save"));
    const QJsonObject emission = frame(0, QStringLiteral("`anonymous namespace'::Form::changed"));
    const QJsonObject notify = frame(0, QStringLiteral("MyApplication::notify"));
    const QJsonObject internal =
            frame(1, QStringLiteral("QCoreApplication::notifyInternal2(QObject*, QEvent*)"));
    EXPECT_EQ(Detail::causeIn({ tool, own }, someModules()), -1);
    EXPECT_EQ(Detail::causeIn({ emission, own }, someModules(), QStringLiteral("changed")), 1);
    EXPECT_EQ(Detail::causeIn({ notify, internal, own }, someModules()), 2);
    // Another notify() is the application's code like any other.
    EXPECT_EQ(Detail::causeIn({ notify, own }, someModules()), 0);
}

// A sanitizer's runtime is in the application's module.
TEST(EventCause, NotASanitizersRuntime)
{
    const QJsonArray frames{
        frame(0, QStringLiteral("___interceptor_free")),
        frame(0, QStringLiteral("__tsan::ScopedInterceptor::~ScopedInterceptor()")),
        frame(0, QStringLiteral("Window::save()"))
    };
    EXPECT_EQ(Detail::causeIn(frames, someModules()), 2);
    // A name that only looks like one.
    EXPECT_EQ(Detail::causeIn({ frame(0, QStringLiteral("asanaSync()")) }, someModules()), 0);
    const QJsonArray waiting{ frame(0, QStringLiteral("__tsan::CallUserSignalHandler(int)")),
                              frame(0,
                                    QStringLiteral("sighandler(int, __sanitizer::"
                                                   "__sanitizer_siginfo*, void*)")),
                              frame(0, QStringLiteral("___interceptor_ppoll")),
                              frame(1,
                                    QStringLiteral("QEventDispatcherUNIX::processEvents(int)")) };
    EXPECT_EQ(Detail::idleIn(waiting), QStringLiteral("event loop"));
}

TEST(EventCause, NotTheSignalsOwnFunction)
{
    const QJsonArray frames{ frame(0, QStringLiteral("Document::changed(int)")),
                             frame(0, QStringLiteral("Document::changed(QString const&)")) };
    // Only once: an overload that emits the other is the application's code.
    EXPECT_EQ(Detail::causeIn(frames, someModules(), QStringLiteral("changed")), 1);
    EXPECT_EQ(Detail::causeIn(frames, someModules()), 0);
}

// A debug build doesn't inline Qt's inline functions; an application's own class may be named
// like Qt's.
TEST(EventCause, NotQtsInlineFunctionsUnlessThereIsNoOther)
{
    const QJsonObject inlined = frame(0, QStringLiteral("QWidget::setFocus()"));
    const QJsonObject own = frame(0, QStringLiteral("(anonymous namespace)::Form::changed(int)"));
    EXPECT_EQ(Detail::causeIn({ inlined, own }, someModules()), 1);
    EXPECT_EQ(Detail::causeIn({ inlined, own }, someModules(), QStringLiteral("changed")), 0);
}

// input_text gives a widget focus: a tool's doing, with a static Sonde in the application's
// module and the function Sonde invoked it by inline there too.
TEST(EventCause, NothingBelowSonde)
{
    const QJsonObject invoke =
            frame(0, QStringLiteral("void QMetaObject::invokeMethod<void>(QObject*, char const*)"));
    const QJsonObject tool = frame(0, QStringLiteral("Sonde::Gui::focus(QObject*)"));
    const QJsonObject slot = frame(0, QStringLiteral("Window::clicked()"));
    const QJsonObject main = frame(0, QStringLiteral("main"));
    EXPECT_EQ(Detail::causeIn({ invoke, tool, main }, someModules()), -1);
    EXPECT_EQ(Detail::causeIn({ invoke, slot, tool, main }, someModules()), 1);
}

// A packaged application's own libraries are among the system's.
TEST(EventCause, AnInstalledLibrarysFunctionWhenThereIsNoOther)
{
    const QJsonObject installed = frame(2, QStringLiteral("ViewContainer::activate()"));
    const QJsonObject c = frame(2, QStringLiteral("xcb_flush"));
    EXPECT_EQ(Detail::causeIn({ c, installed }, someModules()), 1);
    EXPECT_EQ(Detail::causeIn({ c, installed, frame(0, QStringLiteral("Window::show()")) },
                              someModules()),
              2);
}

#if defined(Q_OS_LINUX)

namespace {

/// @brief So that ownFunction() isn't folded with another.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile int g_calls = 0;

/// @brief A function no other module can name.
__attribute__((noinline)) void ownFunction()
{
    g_calls = g_calls + 1;
}

/// @brief The address of ownFunction().
quintptr ownAddress()
{
    return reinterpret_cast<quintptr>(
            &ownFunction); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): its address
}

/// @brief This program's build ID, as Sonde gives it.
QString ownBuildId()
{
    Detail::RawStack stack;
    stack.pcs.front() = ownAddress();
    stack.count = 1;
    Detail::FrameNamer namer;
    namer.frames(stack);
    return namer.modules().first().toObject().value(QStringLiteral("buildId")).toString();
}

} // namespace

TEST(ElfSymbols, NamesAFunctionThatIsNotExported)
{
    ownFunction();
    const quintptr base = Detail::moduleRange(ownAddress()).low;
    ASSERT_NE(base, 0U);
    if (ownBuildId().isEmpty())
        GTEST_SKIP() << "this toolchain writes no build IDs";
    const QByteArray name =
            Detail::ElfSymbols::nameAt(base, { }, ownAddress(), [] { return ownBuildId(); });
    EXPECT_TRUE(name.contains("ownFunction")) << name.toStdString();
    // The same from a stack.
    Detail::RawStack stack;
    stack.pcs.front() = ownAddress();
    stack.count = 1;
    const QJsonArray frames = Detail::FrameNamer().frames(stack);
    EXPECT_TRUE(frames.first()
                        .toObject()
                        .value(QStringLiteral("name"))
                        .toString()
                        .contains(QStringLiteral("ownFunction")));
    // The ELF header is in no function.
    EXPECT_TRUE(Detail::ElfSymbols::nameAt(base, { }, base, [] { return ownBuildId(); }).isEmpty());
}

// The loader knows it by its name alone then, which is no file here.
TEST(ElfSymbols, AProgramFoundThroughPathNamesItsFunctions)
{
    const QFileInfo own(QCoreApplication::applicationFilePath());
    QProcess child;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PATH"),
               own.path() + QLatin1Char(':') + env.value(QStringLiteral("PATH")));
    child.setProcessEnvironment(env);
    child.setWorkingDirectory(QStringLiteral("/"));
    child.setProcessChannelMode(QProcess::MergedChannels);
    // By a shell: QProcess would give it its whole path.
    child.start(QStringLiteral("sh"),
                { QStringLiteral("-c"),
                  own.fileName()
                          + QStringLiteral(" --gtest_filter="
                                           "ElfSymbols.NamesAFunctionThatIsNotExported") });
    ASSERT_TRUE(child.waitForFinished());
    const std::string output = child.readAll().toStdString();
    EXPECT_EQ(child.exitCode(), 0) << output;
    EXPECT_NE(output.find("[  PASSED  ] 1 test"), std::string::npos) << output;
}

// Design 0016: no wrong names. A file rebuilt since it was loaded has others at its addresses.
TEST(ElfSymbols, AFileOfAnotherBuildNamesNothing)
{
    const quintptr base = Detail::moduleRange(ownAddress()).low;
    for (const char *id : { "", "0123456789abcdef" }) {
        EXPECT_TRUE(Detail::ElfSymbols::nameAt(base, QCoreApplication::applicationFilePath(),
                                               ownAddress(),
                                               [id] { return QString::fromLatin1(id); })
                            .isEmpty());
    }
}

TEST(ElfSymbols, AStrippedOrDamagedFileNamesNothing)
{
    const QTemporaryDir dir;
    const quintptr base = Detail::moduleRange(ownAddress()).low;
    const QString id = ownBuildId();
    const auto nameFrom = [&](const QString &path) {
        return Detail::ElfSymbols::nameAt(base, path, ownAddress(), [&id] { return QString(id); });
    };
    const QString whole = dir.filePath(QStringLiteral("whole"));
    ASSERT_TRUE(QFile::copy(QStringLiteral("/proc/self/exe"), whole));
    if (!id.isEmpty()) {
        EXPECT_FALSE(nameFrom(whole).isEmpty());
    }
    // Cut short anywhere, a file gives no name and nothing worse.
    QFile file(whole);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const QByteArray start = file.read(qint64{ 64 } * 1024);
    int n = 0;
    for (const int size : { 0, 3, 63, 64, 100, 700, 4096, 64 * 1024 }) {
        const QString cut = dir.filePath(QStringLiteral("cut%1").arg(n++));
        QFile out(cut);
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        out.write(start.left(size));
        out.close();
        EXPECT_TRUE(nameFrom(cut).isEmpty()) << size;
    }
    EXPECT_TRUE(nameFrom(dir.filePath(QStringLiteral("none"))).isEmpty());
    const QString strip = QStandardPaths::findExecutable(QStringLiteral("strip"));
    if (strip.isEmpty())
        GTEST_SKIP() << "no strip";
    const QString stripped = dir.filePath(QStringLiteral("stripped"));
    ASSERT_EQ(QProcess::execute(strip, { QStringLiteral("-o"), stripped, whole }), 0);
    EXPECT_TRUE(nameFrom(stripped).isEmpty());
}

#endif
