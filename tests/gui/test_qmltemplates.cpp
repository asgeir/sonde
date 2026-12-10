// The QML template libraries and trust (design 0023): ui_template_list, ui_template_save,
// ui_template_delete, ui_open with 'template', and QmlTemplateTrust.

#include "guifixture.h"

#include <sonde/objecttree.h>
#include <sonde/qmltemplatetrust.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A template that shows the check box's state, and an optional object.
QString checkTemplate()
{
    return QStringLiteral("// sonde-template\n"
                          "// description: Whether the check box is checked.\n"
                          "// object: c = check\n"
                          "// object: extra? = objectName:noSuchObject\n"
                          "// written-for: someone-else\n"
                          "import QtQuick\n"
                          "Window { width: 200; height: 60\n"
                          "  Text { objectName: 'label'; text: 'Checked: ' + c.checked + ', extra: "
                          "' + extra } }\n");
}

/// @brief A template that uses the Badge component of its library.
QString badgeTemplate()
{
    return QStringLiteral("// sonde-template\n"
                          "// description: Shows a badge.\n"
                          "import QtQuick\n"
                          "import \"components\"\n"
                          "Item { width: 100; height: 40\n"
                          "  Badge { objectName: 'badge' } }\n");
}

/// @brief The Badge component.
QString badge()
{
    return QStringLiteral("import QtQuick\nRectangle { width: 30; height: 30 }\n");
}

/// @brief GuiTest with both libraries and the trust file in a temporary directory.
class QmlTemplateTest : public GuiTest
{
protected:
    /// @brief Points Sonde at the temporary libraries and trust file.
    void SetUp() override
    {
        ASSERT_TRUE(tmp.isValid());
        m_savedLibrary = qgetenv("SONDE_QML_LIBRARY");
        m_savedConfig = qgetenv("XDG_CONFIG_HOME");
        m_savedTrust = qgetenv("SONDE_TRUST_FILE");
        useProject(QStringLiteral("a"));
        qputenv("XDG_CONFIG_HOME", tmp.filePath(QStringLiteral("config")).toUtf8());
        qunsetenv("SONDE_TRUST_FILE");
        GuiTest::SetUp();
        trust = installQmlWindowTools(server);
    }

    /// @brief Closes the windows and restores the environment.
    void TearDown() override
    {
        call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
        GuiTest::TearDown();
        restore("SONDE_QML_LIBRARY", m_savedLibrary);
        restore("XDG_CONFIG_HOME", m_savedConfig);
        restore("SONDE_TRUST_FILE", m_savedTrust);
    }

    /// @brief Uses the project library of checkout @p checkout.
    void useProject(const QString &checkout)
    {
        const QString dir = tmp.filePath(checkout + QStringLiteral("/.sonde/qml"));
        QDir().mkpath(dir);
        qputenv("SONDE_QML_LIBRARY", dir.toUtf8());
    }

    /// @brief The project library of checkout @p checkout.
    QString projectDir(const QString &checkout = QStringLiteral("a")) const
    {
        return tmp.filePath(checkout + QStringLiteral("/.sonde/qml"));
    }
    /// @brief The user library.
    QString userDir() const { return tmp.filePath(QStringLiteral("config/sonde/qml")); }
    /// @brief The trust file.
    QString trustFile() const { return tmp.filePath(QStringLiteral("config/sonde/trust.json")); }

    /// @brief Saves @p qml as template @p templateName, with extra arguments.
    QJsonObject save(const QString &templateName, const QString &qml,
                     const QJsonObject &extra = { })
    {
        QJsonObject args = extra;
        args.insert(QStringLiteral("name"), templateName);
        args.insert(QStringLiteral("qml"), qml);
        return call(QStringLiteral("ui_template_save"), args);
    }

    /// @brief Opens template @p templateName, with extra arguments.
    QJsonObject open(const QString &templateName, const QJsonObject &extra = { })
    {
        QJsonObject args = extra;
        args.insert(QStringLiteral("template"), templateName);
        return call(QStringLiteral("ui_open"), args);
    }

    /// @brief Writes @p text to @p path directly, as an agent with a shell would.
    static void writeFile(const QString &path, const QString &text)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text.toUtf8());
    }

    /// @brief The window an ui_open result names.
    static QQuickWindow *windowOf(const QJsonObject &result)
    {
        const QString id = result.value(QStringLiteral("structuredContent"))
                                   .toObject()
                                   .value(QStringLiteral("window"))
                                   .toString();
        return qobject_cast<QQuickWindow *>(ObjectTree::find(id).value_or(nullptr));
    }

    /// @brief The trust file's entries.
    QJsonArray trustEntries() const
    {
        QFile f(trustFile());
        if (!f.open(QIODevice::ReadOnly))
            return { };
        return QJsonDocument::fromJson(f.readAll())
                .object()
                .value(QStringLiteral("files"))
                .toArray();
    }

    QTemporaryDir tmp; ///< Holds the checkouts and the configuration directory.
    QmlTemplateTrust *trust = nullptr; ///< The server's trust object.

private:
    /// @brief Sets @p name back to @p value (unset if it was empty).
    static void restore(const char *name, const QByteArray &value)
    {
        if (value.isEmpty()) {
            qunsetenv(name);
        } else {
            qputenv(name, value);
        }
    }

    QByteArray m_savedLibrary; ///< SONDE_QML_LIBRARY before the test.
    QByteArray m_savedConfig; ///< XDG_CONFIG_HOME before the test.
    QByteArray m_savedTrust; ///< SONDE_TRUST_FILE before the test.
};

/// @brief Whether tool result @p r is an error.
bool isError(const QJsonObject &r)
{
    return r.value(QStringLiteral("isError")).toBool();
}

} // namespace

TEST_F(QmlTemplateTest, SavedTemplatesListAndOpen)
{
    const QJsonObject saved = save(QStringLiteral("check-state"), checkTemplate());
    ASSERT_FALSE(isError(saved)) << resultText(saved).toStdString();
    EXPECT_TRUE(QFileInfo::exists(projectDir() + QStringLiteral("/check-state.qml")));
    EXPECT_TRUE(resultText(saved).contains(QStringLiteral("trusted in this checkout only")));

    const QJsonObject listed = call(QStringLiteral("ui_template_list"));
    const QJsonObject listedEntry = templateEntry(listed, QStringLiteral("check-state"));
    EXPECT_EQ(listedEntry.value(QStringLiteral("library")).toString(), QStringLiteral("project"));
    EXPECT_EQ(listedEntry.value(QStringLiteral("description")).toString(),
              QStringLiteral("Whether the check box is checked."));
    EXPECT_EQ(listedEntry.value(QStringLiteral("objects")).toArray(),
              (QJsonArray{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("c") },
                                        { QStringLiteral("spec"), QStringLiteral("check") },
                                        { QStringLiteral("optional"), false } },
                           QJsonObject{ { QStringLiteral("name"), QStringLiteral("extra") },
                                        { QStringLiteral("spec"),
                                          QStringLiteral("objectName:noSuchObject") },
                                        { QStringLiteral("optional"), true } } }));
    const QJsonObject entry = listed.value(QStringLiteral("structuredContent"))
                                      .toObject()
                                      .value(QStringLiteral("templates"))
                                      .toArray()
                                      .at(0)
                                      .toObject();
    EXPECT_TRUE(entry.value(QStringLiteral("trusted")).toBool());
    EXPECT_EQ(entry.value(QStringLiteral("writtenFor")).toString(), QStringLiteral("someone-else"));

    const QJsonObject r = open(QStringLiteral("check-state"));
    ASSERT_FALSE(isError(r)) << resultText(r).toStdString();
    const QString reply = resultText(r);
    EXPECT_TRUE(reply.contains(QStringLiteral("Template: check-state (project library")));
    EXPECT_TRUE(reply.contains(QStringLiteral("Not found, so null: extra"))) << reply.toStdString();
    EXPECT_TRUE(reply.contains(QStringLiteral("written for someone-else"))) << reply.toStdString();
    QQuickWindow *w = windowOf(r);
    ASSERT_NE(w, nullptr);
    EXPECT_EQ(w->title(), QStringLiteral("check-state"));
    auto *label = w->findChild<QObject *>(QStringLiteral("label"));
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->property("text").toString(), QStringLiteral("Checked: false, extra: null"));
    check->setChecked(true);
    EXPECT_EQ(label->property("text").toString(), QStringLiteral("Checked: true, extra: null"));
}

TEST_F(QmlTemplateTest, CallerObjectsReplaceTheDefaults)
{
    ASSERT_FALSE(isError(save(QStringLiteral("check-state"), checkTemplate())));
    // The default for c is gone from the application: the reply says it may be out of date.
    const QJsonObject stale = open(
            QStringLiteral("check-state"),
            { { QStringLiteral("objects"),
                QJsonObject{ { QStringLiteral("extra"), QStringLiteral("noSuchEither") } } } });
    EXPECT_TRUE(isError(stale)); // a spec the caller gives must be found
    const QJsonObject r =
            open(QStringLiteral("check-state"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("extra"), QStringLiteral("slider") } } } });
    ASSERT_FALSE(isError(r)) << resultText(r).toStdString();
    EXPECT_FALSE(resultText(r).contains(QStringLiteral("Not found")));
}

TEST_F(QmlTemplateTest, MissingDefaultObjectIsExplained)
{
    QString qml = checkTemplate();
    qml.replace(QStringLiteral("object: c = check"), QStringLiteral("object: c = renamedCheck"));
    ASSERT_FALSE(isError(save(QStringLiteral("stale"), qml)));
    const QJsonObject r = open(QStringLiteral("stale"));
    ASSERT_TRUE(isError(r));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("template's default")))
            << resultText(r).toStdString();
}

TEST_F(QmlTemplateTest, SaveChecksBeforeWriting)
{
    const QJsonObject noHeader =
            save(QStringLiteral("plain"), QStringLiteral("import QtQuick\nItem {}\n"));
    EXPECT_TRUE(isError(noHeader));
    EXPECT_TRUE(resultText(noHeader).contains(QStringLiteral("// sonde-template")));

    const QJsonObject broken = save(QStringLiteral("broken"),
                                    QStringLiteral("// sonde-template\n// description: x\n"
                                                   "import QtQuick\nItem { width: }\n"));
    EXPECT_TRUE(isError(broken));
    EXPECT_TRUE(resultText(broken).contains(QStringLiteral("errors")));

    EXPECT_TRUE(isError(save(QStringLiteral("Bad Name"), checkTemplate())));
    EXPECT_TRUE(isError(save(QStringLiteral("plot"), badge(),
                             { { QStringLiteral("component"), true } }))); // not a type name
    EXPECT_FALSE(QFileInfo::exists(projectDir() + QStringLiteral("/plain.qml")));
    EXPECT_FALSE(QFileInfo::exists(projectDir() + QStringLiteral("/broken.qml")));

    ASSERT_FALSE(isError(save(QStringLiteral("check-state"), checkTemplate())));
    EXPECT_TRUE(isError(save(QStringLiteral("check-state"), checkTemplate())));
    EXPECT_FALSE(isError(save(QStringLiteral("check-state"), checkTemplate(),
                              { { QStringLiteral("replace"), true } })));
}

TEST_F(QmlTemplateTest, ComponentsAreSharedAndChecked)
{
    ASSERT_FALSE(isError(
            save(QStringLiteral("Badge"), badge(), { { QStringLiteral("component"), true } })));
    ASSERT_FALSE(isError(save(QStringLiteral("badge"), badgeTemplate())));
    const QJsonObject badgeEntry =
            templateEntry(call(QStringLiteral("ui_template_list")), QStringLiteral("Badge"));
    EXPECT_EQ(badgeEntry.value(QStringLiteral("library")).toString(), QStringLiteral("project"));
    EXPECT_TRUE(badgeEntry.value(QStringLiteral("trusted")).toBool());
    const QJsonObject r = open(QStringLiteral("badge"));
    ASSERT_FALSE(isError(r)) << resultText(r).toStdString();
    ASSERT_NE(windowOf(r)->findChild<QObject *>(QStringLiteral("badge")), nullptr);
    call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });

    // A component changed behind the template's back stops it from opening.
    writeFile(projectDir() + QStringLiteral("/components/Badge.qml"),
              QStringLiteral("import QtQuick\nRectangle { width: 31; height: 30 }\n"));
    const QJsonObject refused = open(QStringLiteral("badge"));
    ASSERT_TRUE(isError(refused));
    const QString text = resultText(refused);
    EXPECT_TRUE(text.contains(QStringLiteral("Badge.qml: changed since you trusted it")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("sonde trust components/Badge.qml")))
            << text.toStdString();
}

TEST_F(QmlTemplateTest, FilesWrittenDirectlyAreNotTrusted)
{
    writeFile(projectDir() + QStringLiteral("/direct.qml"), checkTemplate());
    const QJsonObject r = open(QStringLiteral("direct"));
    ASSERT_TRUE(isError(r));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("direct.qml: new")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("sonde trust direct")));
    const QJsonObject directEntry =
            templateEntry(call(QStringLiteral("ui_template_list")), QStringLiteral("direct"));
    EXPECT_FALSE(directEntry.value(QStringLiteral("trusted")).toBool(true));
    EXPECT_EQ(directEntry.value(QStringLiteral("untrusted")).toString(), QStringLiteral("new"));

    // Saved, then changed: no longer trusted.
    ASSERT_FALSE(isError(save(QStringLiteral("check-state"), checkTemplate())));
    writeFile(projectDir() + QStringLiteral("/check-state.qml"),
              checkTemplate() + QStringLiteral("// one more line\n"));
    EXPECT_TRUE(resultText(open(QStringLiteral("check-state")))
                        .contains(QStringLiteral("changed since you trusted it")));
}

TEST_F(QmlTemplateTest, ALinkInTheLibraryIsNotTrustedForWhereItLeads)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "QFile::link makes a shortcut on Windows, not a link";
#endif
    // A checkout can commit a link in its library to a file anywhere.
    const QString elsewhere = tmp.filePath(QStringLiteral("elsewhere/linked.qml"));
    writeFile(elsewhere, checkTemplate());
    ASSERT_TRUE(QFile::link(elsewhere, projectDir() + QStringLiteral("/linked.qml")));
    const QJsonObject r = open(QStringLiteral("linked"));
    ASSERT_TRUE(isError(r)) << "a link in the library opened without trust";
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("linked.qml: new")))
            << resultText(r).toStdString();

    // So can a directory of components, which a template imports. Saving the template
    // compiles it with the guard on (design 0092), so the component is refused then.
    writeFile(tmp.filePath(QStringLiteral("elsewhere/parts/Badge.qml")), badge());
    ASSERT_TRUE(QFile::link(tmp.filePath(QStringLiteral("elsewhere/parts")),
                            projectDir() + QStringLiteral("/components")));
    const QJsonObject refused = save(QStringLiteral("badge"), badgeTemplate());
    ASSERT_TRUE(isError(refused)) << "a component reached through a link compiled without trust";
    EXPECT_TRUE(resultText(refused).contains(QStringLiteral("sonde trust components/Badge.qml")))
            << resultText(refused).toStdString();
}

// Design 0092: saving compiles the template with the guard on, so a component that isn't
// trusted, which could name a plugin in its qmldir, refuses the save rather than loading.
TEST_F(QmlTemplateTest, ASaveWhoseImportIsNotTrustedIsRefused)
{
    writeFile(projectDir() + QStringLiteral("/components/Badge.qml"), badge());
    const QJsonObject refused = save(QStringLiteral("badge"), badgeTemplate());
    ASSERT_TRUE(isError(refused));
    const QString text = resultText(refused);
    EXPECT_TRUE(text.startsWith(QStringLiteral("Not saved: "))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("Badge.qml: new"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("sonde trust components/Badge.qml")))
            << text.toStdString();
    EXPECT_FALSE(QFileInfo::exists(projectDir() + QStringLiteral("/badge.qml")));

    // Once the component is trusted, the same save goes through.
    ASSERT_FALSE(isError(
            save(QStringLiteral("Badge"), badge(),
                 { { QStringLiteral("component"), true }, { QStringLiteral("replace"), true } })));
    const QJsonObject saved = save(QStringLiteral("badge"), badgeTemplate());
    EXPECT_FALSE(isError(saved)) << resultText(saved).toStdString();
}

// Design 0092: trust covers the libraries' files only, so the refusal names what a template
// imports from outside them.
TEST_F(QmlTemplateTest, TheRefusalNamesImportsFromOutsideTheLibraries)
{
    writeFile(tmp.filePath(QStringLiteral("a/shared/Thing.qml")), badge());
    writeFile(projectDir() + QStringLiteral("/outside.qml"),
              QStringLiteral("// sonde-template\n"
                             "// description: Imports from outside.\n"
                             "import QtQuick\n"
                             "import \"../../shared\"\n"
                             "import \"components\"\n"
                             "Item { Thing { } }\n"));
    const QJsonObject refused = open(QStringLiteral("outside"));
    ASSERT_TRUE(isError(refused));
    const QString text = resultText(refused);
    EXPECT_TRUE(text.contains(QStringLiteral("import from outside the libraries")))
            << text.toStdString();
    EXPECT_TRUE(
            text.contains(QFileInfo(tmp.filePath(QStringLiteral("a/shared"))).canonicalFilePath()))
            << text.toStdString();
    EXPECT_FALSE(text.contains(QStringLiteral("/components\n"))) << text.toStdString();
}

TEST_F(QmlTemplateTest, SavedTemplatesAreTrustedOnlyInTheirCheckout)
{
    ASSERT_FALSE(isError(save(QStringLiteral("anywhere"), checkTemplate(),
                              { { QStringLiteral("library"), QStringLiteral("user") } })));
    EXPECT_TRUE(QFileInfo::exists(userDir() + QStringLiteral("/anywhere.qml")));
    ASSERT_FALSE(isError(open(QStringLiteral("anywhere"))));
    call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });

    useProject(QStringLiteral("b"));
    const QJsonObject r = open(QStringLiteral("anywhere"));
    ASSERT_TRUE(isError(r));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("saved in another checkout")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("sonde trust --user anywhere")));
}

TEST_F(QmlTemplateTest, ProjectTemplatesHideUserOnes)
{
    ASSERT_FALSE(isError(save(QStringLiteral("same"), checkTemplate(),
                              { { QStringLiteral("library"), QStringLiteral("user") } })));
    QString project = checkTemplate();
    project.replace(QStringLiteral("Whether the check box is checked."),
                    QStringLiteral("The project's version."));
    ASSERT_FALSE(isError(save(QStringLiteral("same"), project)));
    const QJsonObject listing = call(QStringLiteral("ui_template_list"));
    EXPECT_TRUE(templateEntry(listing, QStringLiteral("same"), QStringLiteral("user"))
                        .value(QStringLiteral("hidden"))
                        .toBool());
    EXPECT_FALSE(templateEntry(listing, QStringLiteral("same"), QStringLiteral("project"))
                         .value(QStringLiteral("hidden"))
                         .toBool(true));
    EXPECT_TRUE(resultText(call(QStringLiteral("ui_template_list"),
                                { { QStringLiteral("name"), QStringLiteral("same") } }))
                        .contains(QStringLiteral("The project's version.")));
    EXPECT_TRUE(
            resultText(open(QStringLiteral("same"))).contains(QStringLiteral("project library")));
}

TEST_F(QmlTemplateTest, DeleteRemovesTheFile)
{
    ASSERT_FALSE(isError(save(QStringLiteral("gone"), checkTemplate())));
    EXPECT_FALSE(isError(call(QStringLiteral("ui_template_delete"),
                              { { QStringLiteral("name"), QStringLiteral("gone") } })));
    EXPECT_FALSE(QFileInfo::exists(projectDir() + QStringLiteral("/gone.qml")));
    EXPECT_TRUE(isError(call(QStringLiteral("ui_template_delete"),
                             { { QStringLiteral("name"), QStringLiteral("gone") } })));
    EXPECT_TRUE(isError(open(QStringLiteral("gone"))));
}

TEST_F(QmlTemplateTest, QmlOrTemplateNotBoth)
{
    EXPECT_TRUE(isError(call(QStringLiteral("ui_open"), { })));
    EXPECT_TRUE(isError(call(QStringLiteral("ui_open"),
                             { { QStringLiteral("qml"), QStringLiteral("import QtQuick\nItem {}") },
                               { QStringLiteral("template"), QStringLiteral("x") } })));
}

TEST_F(QmlTemplateTest, TheApplicationCanAskItsUser)
{
    ASSERT_NE(trust, nullptr);
    EXPECT_FALSE(trust->hasApproval());
    writeFile(projectDir() + QStringLiteral("/components/Badge.qml"), badge());
    writeFile(projectDir() + QStringLiteral("/badge.qml"), badgeTemplate());

    QList<QStringList> asked;
    trust->setTrustApproval([&asked](const TrustRequest &request) {
        QStringList names;
        for (const TrustFile &f : request.files()) {
            names << f.name;
            EXPECT_FALSE(f.source.isEmpty());
            EXPECT_EQ(f.reason, QStringLiteral("new"));
        }
        asked << names;
        request.grant();
        EXPECT_TRUE(request.isAnswered());
    });
    EXPECT_TRUE(trust->hasApproval());
    const QJsonObject r = open(QStringLiteral("badge"));
    trust->setTrustApproval({ });
    EXPECT_FALSE(trust->hasApproval());
    ASSERT_FALSE(isError(r)) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("The user trusted it")));
    // The template first; the component it imports once the engine could read the template.
    ASSERT_EQ(asked.size(), 2);
    EXPECT_EQ(asked.at(0), QStringList{ QStringLiteral("badge") });
    EXPECT_EQ(asked.at(1), QStringList{ QStringLiteral("components/Badge.qml") });
    const QJsonArray entries = trustEntries();
    ASSERT_EQ(entries.size(), 2);
    EXPECT_EQ(entries.at(0).toObject().value(QStringLiteral("where")).toString(),
              QStringLiteral("everywhere"));
    EXPECT_EQ(entries.at(0).toObject().value(QStringLiteral("how")).toString(),
              QStringLiteral("app"));
}

TEST_F(QmlTemplateTest, TheUserCanDecline)
{
    writeFile(projectDir() + QStringLiteral("/direct.qml"), checkTemplate());
    trust->setTrustApproval([](const TrustRequest &request) { request.deny(); });
    const QJsonObject r = open(QStringLiteral("direct"));
    trust->setTrustApproval({ });
    ASSERT_TRUE(isError(r));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("declined"))) << resultText(r).toStdString();
    EXPECT_TRUE(trustEntries().isEmpty());
}

TEST_F(QmlTemplateTest, TrustFileCanBeChosen)
{
    const QString chosen = tmp.filePath(QStringLiteral("mounted/trust.json"));
    qputenv("SONDE_TRUST_FILE", chosen.toUtf8());
    ASSERT_FALSE(isError(save(QStringLiteral("check-state"), checkTemplate())));
    EXPECT_TRUE(QFileInfo::exists(chosen));
    EXPECT_FALSE(QFileInfo::exists(trustFile()));
    const QJsonObject info = call(QStringLiteral("app_info"))
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject()
                                     .value(QStringLiteral("qmlLibraries"))
                                     .toObject();
    EXPECT_EQ(info.value(QStringLiteral("trustFile")).toString(), chosen);
    EXPECT_EQ(info.value(QStringLiteral("projectFoundBy")).toString(),
              QStringLiteral("SONDE_QML_LIBRARY"));
}
