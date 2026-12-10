// The template libraries' locations and the trust store (designs 0023 and 0030), which the
// application and the sonde command share.

#include "trust_p.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <gtest/gtest.h>

#include <array>
#include <utility>

using namespace Sonde::Trust;

namespace {

/// @brief Sets environment variables for a test, and restores them after it.
class Environment
{
public:
    /// @brief Remembers the variables these tests change, and clears them.
    Environment()
    {
        for (const char *name : kNames) {
            m_saved.append({ name, qgetenv(name) });
            qunsetenv(name);
        }
    }
    /// @brief Puts them back.
    ~Environment()
    {
        for (const auto &[name, value] : std::as_const(m_saved)) {
            if (value.isNull()) {
                qunsetenv(name);
            } else {
                qputenv(name, value);
            }
        }
    }
    Q_DISABLE_COPY_MOVE(Environment)

private:
    /// @brief The variables locate() and configDirectory() read.
    static constexpr std::array<const char *, 3> kNames{ "SONDE_QML_LIBRARY", "SONDE_TRUST_FILE",
                                                         "XDG_CONFIG_HOME" };
    QList<std::pair<const char *, QByteArray>> m_saved; ///< Their values before, null for unset.
};

/// @brief Writes @p data to @p path, creating its directory.
void write(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(data);
}

} // namespace

TEST(Trust, ConfigDirectoryFollowsAnAbsoluteXdgConfigHome)
{
    const Environment env;
    const QTemporaryDir tmp;
    qputenv("XDG_CONFIG_HOME", tmp.path().toUtf8());
    EXPECT_EQ(configDirectory(), QDir::cleanPath(tmp.path() + QStringLiteral("/sonde")));
    qputenv("XDG_CONFIG_HOME", "relative/ignored");
    EXPECT_FALSE(configDirectory().startsWith(QStringLiteral("relative")));
}

TEST(Trust, LocateFindsTheLibraryAboveTheFirstStartThatHasOne)
{
    const Environment env;
    const QTemporaryDir tmp;
    QDir(tmp.path()).mkpath(QStringLiteral("checkout/.sonde/qml"));
    QDir(tmp.path()).mkpath(QStringLiteral("checkout/src/deep"));
    QDir(tmp.path()).mkpath(QStringLiteral("elsewhere/.git"));
    const QString checkout = canonicalOrClean(tmp.filePath(QStringLiteral("checkout")));

    // An existing library wins over a checkout found from an earlier start.
    const Locations where = locate(
            { { tmp.filePath(QStringLiteral("elsewhere")), QStringLiteral("first") },
              { tmp.filePath(QStringLiteral("checkout/src/deep")), QStringLiteral("second") } });
    EXPECT_EQ(where.project, checkout + QStringLiteral("/.sonde/qml"));
    EXPECT_EQ(where.checkoutRoot, checkout);
    EXPECT_EQ(where.projectFoundBy, QStringLiteral("second"));
    EXPECT_EQ(where.scopeKey(), checkout);

    // Without one, the first checkout: where a new library would go.
    const Locations fresh =
            locate({ { tmp.filePath(QStringLiteral("elsewhere")), QStringLiteral("first") } });
    EXPECT_EQ(fresh.project,
              canonicalOrClean(tmp.filePath(QStringLiteral("elsewhere")))
                      + QStringLiteral("/.sonde/qml"));
}

TEST(Trust, LocateTakesTheLibraryAndTrustFileFromTheEnvironment)
{
    const Environment env;
    const QTemporaryDir tmp;
    qputenv("SONDE_QML_LIBRARY", tmp.filePath(QStringLiteral("lib")).toUtf8());
    qputenv("SONDE_TRUST_FILE", tmp.filePath(QStringLiteral("t/trust.json")).toUtf8());
    qputenv("XDG_CONFIG_HOME", tmp.filePath(QStringLiteral("config")).toUtf8());
    const Locations where = locate({ { tmp.path(), QStringLiteral("ignored") } });
    EXPECT_EQ(where.project, QDir::cleanPath(tmp.filePath(QStringLiteral("lib"))));
    EXPECT_EQ(where.projectFoundBy, QStringLiteral("SONDE_QML_LIBRARY"));
    EXPECT_EQ(where.trustFile, QDir::cleanPath(tmp.filePath(QStringLiteral("t/trust.json"))));
    EXPECT_EQ(where.user, QDir::cleanPath(tmp.filePath(QStringLiteral("config/sonde/qml"))));
}

TEST(Trust, StoreTrustsListsAndRevokes)
{
    const QTemporaryDir tmp;
    const TrustStore store(tmp.filePath(QStringLiteral("config/trust.json")));
    QString error;
    EXPECT_EQ(store.entries(&error), QList<Entry>()) << error.toStdString(); // no file yet

    const QString path = tmp.filePath(QStringLiteral("lib/hello.qml"));
    const QString hash = sha256("hello");
    EXPECT_EQ(store.untrustedReason(path, hash, QStringLiteral("/checkout")),
              QStringLiteral("new"));
    ASSERT_TRUE(store.trust({ { QStringLiteral("hello"), path, hash } }, false,
                            QStringLiteral("/checkout"), QStringLiteral("user"), &error))
            << error.toStdString();
    EXPECT_TRUE(store.untrustedReason(path, hash, QStringLiteral("/checkout")).isEmpty());
    EXPECT_EQ(store.untrustedReason(path, hash, QStringLiteral("/other")),
              QStringLiteral("saved in another checkout"));
    EXPECT_EQ(store.untrustedReason(path, sha256("changed"), QStringLiteral("/checkout")),
              QStringLiteral("changed since you trusted it"));

    // Trusting the same content in the same place again records nothing new.
    ASSERT_TRUE(store.trust({ { QStringLiteral("hello"), path, hash } }, false,
                            QStringLiteral("/checkout"), QStringLiteral("user"), &error));
    const auto entries = store.entries(&error);
    ASSERT_TRUE(entries.has_value());
    ASSERT_EQ(entries->size(), 1);
    EXPECT_EQ(entries->first().name, QStringLiteral("hello"));
    EXPECT_EQ(entries->first().where, QStringLiteral("/checkout"));
    EXPECT_EQ(entries->first().how, QStringLiteral("user"));

    EXPECT_EQ(store.revoke({ QStringLiteral("/not/trusted.qml") }, &error), 0);
    EXPECT_EQ(store.revoke({ path }, &error), 1);
    EXPECT_EQ(store.entries(&error), QList<Entry>());
}

TEST(Trust, AStoreSondeDidNotWriteIsAnError)
{
    const QTemporaryDir tmp;
    const QString file = tmp.filePath(QStringLiteral("trust.json"));
    write(file, "not json");
    const TrustStore store(file);
    QString error;
    EXPECT_FALSE(store.entries(&error).has_value());
    EXPECT_TRUE(error.contains(QStringLiteral("not a trust file"))) << error.toStdString();
    EXPECT_EQ(store.revoke({ QStringLiteral("x") }, &error), -1);
}

TEST(Trust, RepathMovesTheGrantsOfMovedFiles)
{
    const QTemporaryDir tmp;
    const QString file = tmp.filePath(QStringLiteral("trust.json"));
    const TrustStore store(file);
    QString error;

    // Nothing to move, and no store: none is written.
    EXPECT_EQ(store.repath({ { QStringLiteral("/a.qml"), QStringLiteral("/b.qml") } }, &error), 0);
    EXPECT_FALSE(QFile::exists(file));

    const QString a = tmp.filePath(QStringLiteral("old/a.qml"));
    const QString b = tmp.filePath(QStringLiteral("old/b.qml"));
    ASSERT_TRUE(store.trust(
            { { QStringLiteral("a"), a, sha256("a") }, { QStringLiteral("b"), b, sha256("b") } },
            true, QString(), QStringLiteral("user"), &error))
            << error.toStdString();
    const QString moved = tmp.filePath(QStringLiteral("new/a.qml"));
    EXPECT_EQ(store.repath({ { a, moved } }, &error), 1) << error.toStdString();
    const auto entries = store.entries(&error);
    ASSERT_TRUE(entries.has_value());
    ASSERT_EQ(entries->size(), 2);
    EXPECT_EQ(entries->at(0).path, moved);
    EXPECT_EQ(entries->at(0).name, QStringLiteral("a"));
    EXPECT_EQ(entries->at(1).path, b);
}

// Design 0092: the imports by path that lead outside the libraries, which trust doesn't cover.
TEST(Trust, OutsideImportsAreThoseThatLeaveTheLibraries)
{
    const QTemporaryDir tmp;
    const QString library = tmp.filePath(QStringLiteral("lib"));
    ASSERT_TRUE(QDir().mkpath(library + QStringLiteral("/components")));
    ASSERT_TRUE(QDir().mkpath(tmp.filePath(QStringLiteral("shared"))));
    const QByteArray qml = "import QtQuick\n"
                           "import \"components\"\n"
                           "import \"../shared\"\n"
                           "  import \"../shared/util.js\" as Util\n"
                           "import \"qrc:/elsewhere\"\n"
                           "import \"https://example.com/x\"\n"
                           "Item {}\n";
    const QStringList outside = Sonde::Trust::outsideImports(library + QStringLiteral("/t.qml"),
                                                             qml, { library, QString() });
    const QString shared = QFileInfo(tmp.filePath(QStringLiteral("shared"))).canonicalFilePath();
    ASSERT_EQ(outside.size(), 2) << outside.join(u' ').toStdString();
    EXPECT_EQ(outside.at(0), shared);
    EXPECT_EQ(outside.at(1), shared + QStringLiteral("/util.js"));
    EXPECT_TRUE(Sonde::Trust::outsideImports(library + QStringLiteral("/t.qml"),
                                             "import \"components\"\n", { library })
                        .isEmpty());
}
