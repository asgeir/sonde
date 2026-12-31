// qml_binding, the QML engine debug service behind it, and the binding-removal log (design 0022).

#include "guifixture.h"

#include <sonde/objecttree.h>

#include <QtCore/QJsonArray>
#include <QtCore/QLibraryInfo>
#include <QtCore/QVersionNumber>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A QML scene with bound and literal properties, in an engine created after
///        installQuickIntegration() (as in an application), so the debug service knows it.
class BindingTest : public GuiTest
{
protected:
    /// @brief Creates the engine and the scene.
    void SetUp() override
    {
        GuiTest::SetUp();
        bindingEngine = std::make_unique<QQmlEngine>();
        QQmlComponent component(bindingEngine.get());
        component.setData(R"(
            import QtQuick
            Item {
                id: root
                objectName: "bindingRoot"
                width: 400; height: 300
                property bool formValid: true
                property int count: 3
                property int doubled: count * 2      // declared in QML, bound
                property int plain: 7                // declared in QML, a literal
                onPlainChanged: console.log("plain")  // a handler, for object_inspect
                Rectangle {
                    id: box
                    objectName: "bindingBox"
                    width: root.width / 2            // QQuickItem::width is BINDABLE
                    height: 50
                }
                Item {
                    id: button
                    objectName: "bindingButton"
                    enabled: root.formValid           // a C++ property, not BINDABLE
                }
                Item {
                    objectName: "twins"
                    Item { opacity: root.formValid ? 1 : 0.5 }   // bound
                    Item { opacity: 0.5 }                          // looks the same, but isn't
                }
                Item {
                    objectName: "repeated"
                    Repeater {
                        model: 3
                        Item {
                            objectName: "delegate"
                            property int n: index
                            opacity: root.formValid ? 1 : 0
                            Item { objectName: "inner"; enabled: root.formValid }
                            Component.onCompleted: if (index === 1) opacity = 0.25
                        }
                    }
                }
                function breakBindings() {
                    button.enabled = false
                    root.doubled = 1
                    box.width = 10
                }
            })",
                          QUrl(QStringLiteral("qrc:/test/Bindings.qml")));
        scene.reset(component.create());
        ASSERT_TRUE(scene) << component.errorString().toStdString();
        scene->setParent(QCoreApplication::instance()); // reachable in the object tree
    }

    /// @brief Destroys the scene and its engine.
    void TearDown() override
    {
        scene.reset();
        bindingEngine.reset();
        GuiTest::TearDown();
    }

    /// @brief qml_binding for @p spec (and @p property, if given), as text.
    QString binding(const QString &spec, const QString &property = { })
    {
        QJsonObject args{ { QStringLiteral("object"), spec } };
        if (!property.isEmpty())
            args.insert(QStringLiteral("property"), property);
        return text(QStringLiteral("qml_binding"), args);
    }

    std::unique_ptr<QQmlEngine> bindingEngine; ///< Created after installQuickIntegration().
    std::unique_ptr<QObject> scene; ///< The scene's root item.
};

} // namespace

TEST_F(BindingTest, ServiceIsAvailable)
{
    // The service connects after the engine starts, and until its handshake is done
    // app_info rightly says "connecting". A qml_binding query is answered once the handshake
    // ends, so ask one first: the race was this test's, reading app_info before that.
    binding(QStringLiteral("bindingRoot"), QStringLiteral("plain"));
    const QJsonObject info =
            call(QStringLiteral("app_info")).value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(info.value(QStringLiteral("qmlBindingInspection")).toString(),
              QStringLiteral("available"));
}

TEST_F(BindingTest, ListsBoundPropertiesAndSeesBindingsBreak)
{
    const QString buttonText = binding(QStringLiteral("bindingButton"));
    EXPECT_TRUE(buttonText.contains(QStringLiteral("declared at qrc:/test/Bindings.qml:")))
            << buttonText.toStdString();
    EXPECT_TRUE(buttonText.contains(QStringLiteral("(id: button)"))) << buttonText.toStdString();
    EXPECT_TRUE(buttonText.contains(QStringLiteral("  enabled: bool = true")))
            << buttonText.toStdString();

    EXPECT_TRUE(binding(QStringLiteral("bindingRoot"), QStringLiteral("doubled"))
                        .contains(QStringLiteral("doubled: bound")));
    EXPECT_TRUE(binding(QStringLiteral("bindingRoot"), QStringLiteral("plain"))
                        .contains(QStringLiteral("plain: not bound")));
    EXPECT_TRUE(binding(QStringLiteral("bindingBox"), QStringLiteral("width"))
                        .contains(QStringLiteral("width: bound")));

    ASSERT_TRUE(QMetaObject::invokeMethod(scene.get(), "breakBindings"));

    const QString enabled = binding(QStringLiteral("bindingButton"), QStringLiteral("enabled"));
    EXPECT_TRUE(enabled.contains(QStringLiteral("enabled: not bound; value false (bool)")))
            << enabled.toStdString();
    EXPECT_TRUE(enabled.contains(QStringLiteral("qt.qml.binding.removal")))
            << enabled.toStdString();
    EXPECT_TRUE(binding(QStringLiteral("bindingRoot"), QStringLiteral("doubled"))
                        .contains(QStringLiteral("doubled: not bound")));
    EXPECT_TRUE(binding(QStringLiteral("bindingBox"), QStringLiteral("width"))
                        .contains(QStringLiteral("width: not bound")));
}

TEST_F(BindingTest, BrokenBindingsAreLoggedWithWhereTheyWereDeclared)
{
    ASSERT_TRUE(QMetaObject::invokeMethod(scene.get(), "breakBindings"));
    QString events;
    const bool seen = waitUntil([&] {
        events = text(QStringLiteral("event_read"),
                      { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("log") } },
                        { QStringLiteral("contains"), QStringLiteral("qt.qml.binding.removal") } });
        return events.contains(QStringLiteral("QQuickItem::enabled"));
    });
    EXPECT_TRUE(seen) << events.toStdString();
    EXPECT_TRUE(events.contains(QStringLiteral("that was initially bound at "
                                               "qrc:/test/Bindings.qml:")))
            << events.toStdString();
}

TEST_F(BindingTest, ABindingMadeByQmlEvalSaysWhereItCameFrom)
{
    // qml_eval's code is named, so a binding it made isn't reported as bound at ":0" when an
    // assignment breaks it later.
    const auto eval = [this](const QString &expression) {
        return text(QStringLiteral("qml_eval"),
                    { { QStringLiteral("object"), QStringLiteral("bindingRoot") },
                      { QStringLiteral("expression"), expression } });
    };
    eval(QStringLiteral("plain = Qt.binding(function() { return count + 1 })"));
    eval(QStringLiteral("plain = 1"));
    QString events;
    const bool seen = waitUntil([&] {
        events = text(QStringLiteral("event_read"),
                      { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("log") } },
                        { QStringLiteral("contains"), QStringLiteral("::plain") } });
        return events.contains(QStringLiteral("initially bound at"));
    });
    EXPECT_TRUE(seen) << events.toStdString();
    EXPECT_TRUE(events.contains(QStringLiteral("initially bound at sonde:qml_eval:1")))
            << events.toStdString();
}

TEST_F(BindingTest, TellsSiblingsThatLookTheSameApart)
{
    // Neither twin has an objectName or an id: the service's answer is matched by
    // position among the parent's children.
    auto *twins = scene->findChild<QObject *>(QStringLiteral("twins"));
    ASSERT_NE(twins, nullptr);
    ASSERT_EQ(twins->children().size(), 2);
    const QString first =
            binding(ObjectTree::idFor(twins->children().at(0)), QStringLiteral("opacity"));
    const QString second =
            binding(ObjectTree::idFor(twins->children().at(1)), QStringLiteral("opacity"));
    EXPECT_TRUE(first.contains(QStringLiteral("opacity: bound"))) << first.toStdString();
    EXPECT_TRUE(second.contains(QStringLiteral("opacity: not bound"))) << second.toStdString();
}

TEST_F(BindingTest, ObjectsNotCreatedByQmlGetBindablePropertiesOnly)
{
    const QString formText = binding(QStringLiteral("form"));
    EXPECT_TRUE(formText.contains(QStringLiteral("this object wasn't created by QML")))
            << formText.toStdString();
    EXPECT_TRUE(fails(QStringLiteral("qml_binding"),
                      { { QStringLiteral("object"), QStringLiteral("bindingButton") },
                        { QStringLiteral("property"), QStringLiteral("nosuch") } }));
}

TEST_F(BindingTest, TellsDelegatesApartByTheirValues)
{
    // Each delegate is a component instance with the same objectName, id and file;
    // the service's listing is matched by property values (n differs).
    auto *repeated =
            qobject_cast<QQuickItem *>(scene->findChild<QObject *>(QStringLiteral("repeated")));
    ASSERT_NE(repeated, nullptr);
    QList<QQuickItem *> delegates;
    for (QQuickItem *item : repeated->childItems()) {
        if (item->objectName() == QLatin1String("delegate"))
            delegates << item;
    }
    ASSERT_EQ(delegates.size(), 3);
    if (QLibraryInfo::version() < QVersionNumber(6, 12)) {
        // Before 6.12 the service doesn't list delegates (they are created in child
        // contexts, and have no QObject parent to walk down from): say so.
        const QString t = binding(ObjectTree::idFor(delegates.at(0)));
        EXPECT_TRUE(t.contains(QStringLiteral("before Qt 6.12"))) << t.toStdString();
        GTEST_SKIP() << "Qt " << qVersion() << " doesn't list delegates to the debug service";
    }
    for (int i = 0; i < 3; ++i) {
        const QString t = binding(ObjectTree::idFor(delegates.at(i)), QStringLiteral("opacity"));
        const bool bound = i != 1; // delegate 1 assigned its opacity in onCompleted
        EXPECT_TRUE(t.contains(bound ? QStringLiteral("opacity: bound")
                                     : QStringLiteral("opacity: not bound")))
                << i << ": " << t.toStdString();
    }
    // And an object inside a delegate, reached by walking down from it.
    auto *inner = delegates.at(2)->findChild<QObject *>(QStringLiteral("inner"));
    ASSERT_NE(inner, nullptr);
    const QString t = binding(ObjectTree::idFor(inner), QStringLiteral("enabled"));
    EXPECT_TRUE(t.contains(QStringLiteral("enabled: bound"))) << t.toStdString();
}

TEST_F(BindingTest, InspectCountsQmlsConnectionsWithoutListingThem)
{
    // Design 0125: QML's handlers and bindings aren't in Qt's connection lists.
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("bindingRoot") },
                             { QStringLiteral("filter"), QStringLiteral("Changed") },
                             { QStringLiteral("connections"), true } });
    // A handler...
    EXPECT_TRUE(t.contains(QStringLiteral("  void plainChanged() (1 from QML)")))
            << t.toStdString();
    // ...and bindings that depend on the property: Qt counts them alike.
    EXPECT_TRUE(t.contains(QStringLiteral("  void countChanged() (1 from QML)\n")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("  void doubledChanged()\n"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("->"))) << t.toStdString();
}
