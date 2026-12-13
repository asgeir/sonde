// ObjectTree: roots/children providers, object specs, describe() and
// QVariant <-> JSON conversion.

#include <sonde/objecttree.h>

#include "objectspec_p.h"
#include "valuebudget_p.h"

#include "testobject.h"
#include "testsupport.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <new>
#include <thread>

using namespace Sonde;
using namespace Sonde::ObjectTree;
using namespace SondeTest;

namespace {

/// @brief Fixture building a small object tree under the application object.
class ObjectTreeTest : public ::testing::Test
{
protected:
    /// @brief Builds root > {panel > {ok, cancel}, other}.
    void SetUp() override
    {
        root = new TestObject(QCoreApplication::instance(), QStringLiteral("root"));
        panel = new TestObject(root, QStringLiteral("panel"));
        ok = new TestObject(panel, QStringLiteral("ok"));
        ok->m_text = QStringLiteral("&OK");
        cancel = new TestObject(panel, QStringLiteral("cancel"));
        cancel->m_text = QStringLiteral("Cancel");
        cancel->m_enabled = false;
        other = new QObject(root);
        other->setObjectName(QStringLiteral("other"));
    }

    /// @brief Deletes the tree.
    void TearDown() override { delete root; }

    TestObject *root = nullptr; ///< "root", child of the application.
    TestObject *panel = nullptr; ///< "panel" under root.
    TestObject *ok = nullptr; ///< "ok" under panel, text "&OK".
    TestObject *cancel = nullptr; ///< "cancel" under panel, text "Cancel", disabled.
    QObject *other = nullptr; ///< Plain QObject "other" under root.
};

/// @brief jsonToVariant() in the shape of the tests below: the value to @p out, why it failed
///        to @p error (if given).
bool convert(const QJsonValue &json, QMetaType type, QVariant *out, QString *error)
{
    const auto result = jsonToVariant(json, type);
    if (result) {
        *out = *result;
        return true;
    }
    if (error)
        *error = result.error().message;
    return false;
}

} // namespace

TEST_F(ObjectTreeTest, RootsIncludeApplication)
{
    EXPECT_TRUE(roots().contains(QCoreApplication::instance()));
    EXPECT_TRUE(contains(ok));
    EXPECT_FALSE(contains(nullptr));
    const QObject orphan;
    EXPECT_FALSE(contains(&orphan));
}

TEST_F(ObjectTreeTest, ProvidersAddAndReplace)
{
    QObject extra;
    extra.setObjectName(QStringLiteral("extraRoot"));
    addRootsProvider(QStringLiteral("test"),
                     [&] { return QObjectList{ &extra, nullptr, &extra }; });
    EXPECT_EQ(roots().count(&extra), 1);
    EXPECT_EQ(find(QStringLiteral("extraRoot")), &extra);

    // Visual children override: hide "cancel" from the tree.
    addChildrenProvider(QStringLiteral("test"), [this](QObject *o) -> std::optional<QObjectList> {
        if (o == panel)
            return QObjectList{ ok };
        return std::nullopt;
    });
    EXPECT_EQ(children(panel), QObjectList{ ok });
    EXPECT_EQ(children(root), root->children());
    EXPECT_FALSE(find(QStringLiteral("cancel")));

    addRootsProvider(QStringLiteral("test"), [] { return QObjectList(); });
    addChildrenProvider(QStringLiteral("test"),
                        [](QObject *) -> std::optional<QObjectList> { return std::nullopt; });
    EXPECT_FALSE(find(QStringLiteral("extraRoot")));
}

TEST_F(ObjectTreeTest, ProvidersAreRemoved)
{
    QObject extra;
    extra.setObjectName(QStringLiteral("extraRoot"));
    addRootsProvider(QStringLiteral("removed"), [&] { return QObjectList{ &extra }; });
    addChildrenProvider(QStringLiteral("removed"),
                        [this](QObject *o) -> std::optional<QObjectList> {
                            if (o == panel)
                                return QObjectList{ ok };
                            return std::nullopt;
                        });
    addInspectProvider(QStringLiteral("removed"),
                       [](const QObject *) { return QStringList{ QStringLiteral("x: 1") }; });
    ASSERT_EQ(find(QStringLiteral("extraRoot")), &extra);
    ASSERT_EQ(children(panel), QObjectList{ ok });
    ASSERT_TRUE(inspectLines(panel).contains(QStringLiteral("x: 1")));

    // Design 0102: by key, or by an empty function, before what they show goes.
    removeRootsProvider(QStringLiteral("removed"));
    removeChildrenProvider(QStringLiteral("removed"));
    addInspectProvider(QStringLiteral("removed"), { });
    EXPECT_FALSE(find(QStringLiteral("extraRoot")));
    EXPECT_EQ(children(panel), panel->children());
    EXPECT_FALSE(inspectLines(panel).contains(QStringLiteral("x: 1")));
    removeInspectProvider(QStringLiteral("not there")); // nothing to remove
    EXPECT_EQ(find(QStringLiteral("cancel")), cancel);
}

TEST_F(ObjectTreeTest, FindTheNearestAncestor)
{
    // Design 0050: '^' looks up from the previous match; '[property]' tests that it is there.
    root->setProperty("coordinate", QStringLiteral("64.1,-21.9"));
    panel->setProperty("coordinate", QVariant()); // there, but null: doesn't count
    EXPECT_EQ(find(QStringLiteral("#ok/^[coordinate]")), root);
    EXPECT_EQ(find(QStringLiteral("#ok/^#panel")), panel);
    EXPECT_EQ(find(QStringLiteral("#ok/^SondeTest::TestObject")), panel); // nearest, not root
    EXPECT_EQ(find(QStringLiteral("#ok/^#root/other")), other); // and down again
    EXPECT_EQ(find(idFor(cancel) + QStringLiteral("/^#root")), root); // from an id
    EXPECT_EQ(find(QStringLiteral("[coordinate]")), root);
    const auto whyNot = [](const QString &spec) {
        const auto found = find(spec);
        return found ? QString() : found.error().message;
    };
    EXPECT_TRUE(whyNot(QStringLiteral("^#root")).contains(QStringLiteral("can't start a spec")));
    EXPECT_TRUE(whyNot(QStringLiteral("#ok/^#nope"))
                        .contains(QStringLiteral("No ancestor of ") + describe(ok)))
            << whyNot(QStringLiteral("#ok/^#nope")).toStdString();
    EXPECT_FALSE(find(QStringLiteral("#ok/^#ok"))); // it starts at the parent
}

TEST_F(ObjectTreeTest, FindBySpec)
{
    EXPECT_EQ(find(QStringLiteral("ok")), ok);
    EXPECT_EQ(find(QStringLiteral("#cancel")), cancel);
    EXPECT_EQ(find(QStringLiteral("SondeTest::TestObject#panel")), panel);
    EXPECT_EQ(find(QStringLiteral("root/[text=Cancel]")), cancel);
    EXPECT_EQ(find(QStringLiteral("root/[text=OK]")), ok); // mnemonic ignored
    EXPECT_EQ(find(QStringLiteral("root/[text=\"Cancel\"]")), cancel);
    EXPECT_EQ(find(QStringLiteral("root/[text='&OK']")), ok);
    EXPECT_EQ(find(QStringLiteral("root/panel/cancel")), cancel);
    EXPECT_EQ(find(QStringLiteral(" #other ")), other);
    EXPECT_EQ(find(idFor(cancel)), cancel);

    /// The message find() fails with for @p spec (empty if it found something).
    const auto whyNot = [](const QString &spec) {
        const auto found = find(spec);
        return found ? QString() : found.error().message;
    };
    EXPECT_FALSE(find(QStringLiteral("root/[text=Nope]")));
    EXPECT_TRUE(whyNot(QStringLiteral("root/[text=Nope]")).contains(QStringLiteral("below")));
    EXPECT_FALSE(find(QStringLiteral("root/[nosuchprop=1]")));
    EXPECT_FALSE(find(QStringLiteral("QTimer#ok")));
    EXPECT_FALSE(find(QStringLiteral("#nope")));
    EXPECT_FALSE(whyNot(QStringLiteral("#nope")).contains(QStringLiteral("below")));
    EXPECT_FALSE(whyNot(QStringLiteral("#nope")).isEmpty());
    EXPECT_TRUE(whyNot(QStringLiteral("")).contains(QStringLiteral("Empty")));
    EXPECT_TRUE(whyNot(QStringLiteral("bad[seg")).contains(QStringLiteral("Cannot parse")));
    EXPECT_TRUE(whyNot(QStringLiteral("@0x1")).contains(QStringLiteral("No live object")));
    // An id copied without its '@' (KDE field test): say what's missing.
    const QString bare = idFor(cancel).mid(1);
    EXPECT_TRUE(whyNot(bare).contains(QStringLiteral("needs its '@', as in '@") + bare))
            << whyNot(bare).toStdString();
    EXPECT_TRUE(whyNot(QStringLiteral("root/0x1~2")).contains(QStringLiteral("needs its '@'")));
    EXPECT_FALSE(whyNot(QStringLiteral("nope")).contains(QStringLiteral("needs its '@'")));
    EXPECT_FALSE(find(QStringLiteral("@zz")));
    EXPECT_NE(find(QStringLiteral("nope")), nullptr); // an error equals no pointer, not even null
}

// Design 0091: an id names one object, never another made later at its address.
TEST_F(ObjectTreeTest, AnIdOfAGoneObjectDoesNotNameTheNextObjectAtItsAddress)
{
    const auto whyNot = [](const QString &spec) {
        const auto found = find(spec);
        return found ? QString() : found.error().message;
    };
    // Another object in the same memory: the address is reused for certain.
    alignas(TestObject) std::array<std::byte, sizeof(TestObject)> storage{ };
    auto *first = new (storage.data()) TestObject(root, QStringLiteral("first"));
    const QString firstId = idFor(first);
    EXPECT_FALSE(firstId.contains(u'~')); // the first at an address: today's form
    EXPECT_EQ(idFor(first), firstId); // an object's id doesn't change
    EXPECT_EQ(find(firstId), first);
    first->~TestObject();

    auto *second = new (storage.data()) TestObject(root, QStringLiteral("first"));
    EXPECT_TRUE(whyNot(firstId).contains(QStringLiteral("has been destroyed")))
            << whyNot(firstId).toStdString();
    const QString secondId = idFor(second);
    EXPECT_EQ(secondId, firstId + QStringLiteral("~2"));
    EXPECT_EQ(find(secondId), second);
    EXPECT_EQ(find(secondId + QStringLiteral("/^#root")), root); // with a path after it
    EXPECT_FALSE(find(firstId + QStringLiteral("/^#root")));
    second->~TestObject();
}

TEST_F(ObjectTreeTest, AnIdWithAGenerationNotHandedOutIsRefused)
{
    const QString id = idFor(cancel);
    EXPECT_EQ(find(id), cancel);
    EXPECT_FALSE(find(id + QStringLiteral("~2"))); // no later object there
    EXPECT_FALSE(find(id + QStringLiteral("~0")));
    EXPECT_FALSE(find(id + QStringLiteral("~x")));
    EXPECT_FALSE(find(id + QStringLiteral("~")));
}

TEST_F(ObjectTreeTest, AnAddressSondeNeverNamedIsStillFound)
{
    // From a debugger, say: the object there now is the only one Sonde can know of.
    auto *fresh = new QObject(root);
    const QString address = QStringLiteral("@0x%1").arg(reinterpret_cast<quintptr>(fresh), 0, 16);
    EXPECT_EQ(find(address), fresh);
    EXPECT_EQ(idFor(fresh), address);
}

TEST_F(ObjectTreeTest, AnObjectNamedAsItIsDestroyedGivesTheNextAtItsAddressAnotherId)
{
    // signal_watch names destroyed()'s argument: the object, as it goes.
    alignas(QObject) std::array<std::byte, sizeof(QObject)> storage{ };
    auto *dying = new (storage.data()) QObject(root);
    QString dyingId;
    QObject::connect(dying, &QObject::destroyed, root,
                     [&dyingId](QObject *o) { dyingId = idFor(o); });
    dying->~QObject();
    ASSERT_FALSE(dyingId.isEmpty());

    auto *next = new (storage.data()) QObject(root);
    EXPECT_NE(idFor(next), dyingId);
    EXPECT_FALSE(find(dyingId));
    EXPECT_EQ(find(idFor(next)), next);
    next->~QObject();
}

TEST_F(ObjectTreeTest, IdsAreMadeOnAnyThread)
{
    // signal_watch names objects on the thread that emits; ThreadSanitizer checks this.
    std::array<QObject *, 64> objects{ };
    for (QObject *&o : objects)
        o = new QObject(root);
    std::array<QString, 64> theirs;
    std::thread worker([&] {
        for (std::size_t i = 0; i < objects.size(); ++i)
            theirs.at(i) = idFor(objects.at(i));
    });
    std::array<QString, 64> ours;
    for (std::size_t i = objects.size(); i-- > 0;)
        ours.at(i) = idFor(objects.at(i));
    worker.join();
    for (std::size_t i = 0; i < objects.size(); ++i) {
        EXPECT_EQ(theirs.at(i), ours.at(i));
        EXPECT_EQ(find(ours.at(i)), objects.at(i));
    }
}

TEST_F(ObjectTreeTest, StarEqualsMatchesPartOfAValueIgnoringCase)
{
    EXPECT_EQ(find(QStringLiteral("root/[text*=ANC]")), cancel);
    EXPECT_EQ(find(QStringLiteral("root/[text*=ok]")), ok);
    ok->m_text = QStringLiteral("Sa&ve all");
    EXPECT_EQ(find(QStringLiteral("root/[text*=save]")), ok); // mnemonic ignored
    EXPECT_FALSE(find(QStringLiteral("root/[text*=nope]")));
    EXPECT_FALSE(find(QStringLiteral("root/[text=ANC]"))); // '=' still wants the whole value
}

TEST_F(ObjectTreeTest, ASpecPrefersAVisibleObjectAndSaysWhenSeveralMatched)
{
    QStringList notes;
    const MatchNotes collect([&](const QString &note, const QString & /*part*/,
                                 const QString & /*chosen*/) { notes << note; });

    // One match: no note.
    EXPECT_EQ(find(QStringLiteral("#cancel")), cancel);
    EXPECT_TRUE(notes.isEmpty());

    // Breadth-first, the hidden panel comes first; the visible ok wins.
    panel->m_visible = false;
    EXPECT_EQ(find(QStringLiteral("root/SondeTest::TestObject")), ok);
    ASSERT_EQ(notes.size(), 1);
    EXPECT_EQ(notes.first(),
              QStringLiteral("Note: 'SondeTest::TestObject' matched 3 objects (1 hidden); used "
                             "%1, the first visible one. Others: %2 (hidden), %3. Give an id or "
                             "a longer spec to pick another.")
                      .arg(idFor(ok), idFor(panel), idFor(cancel)));

    // Only hidden objects match: the first of them, still.
    notes.clear();
    EXPECT_EQ(find(QStringLiteral("#panel")), panel);
    ok->m_visible = false;
    cancel->m_visible = false;
    EXPECT_EQ(find(QStringLiteral("root/SondeTest::TestObject")), panel);
    ASSERT_EQ(notes.size(), 1);
    EXPECT_TRUE(notes.first().contains(
            QStringLiteral("3 objects, all hidden; used %1, the first.").arg(idFor(panel))));
}

TEST_F(ObjectTreeTest, Describe)
{
    EXPECT_EQ(describe(ok), idFor(ok) + QStringLiteral(" SondeTest::TestObject#ok text=\"&OK\""));
    EXPECT_TRUE(describe(cancel).endsWith(QStringLiteral("(disabled)")));
    panel->m_visible = false;
    EXPECT_TRUE(describe(panel).contains(QStringLiteral("(hidden)")));
    ok->m_text = QString(100, QLatin1Char('x')) + QStringLiteral("\n");
    EXPECT_TRUE(describe(ok).contains(QStringLiteral("...\"")));
    ok->m_text = QStringLiteral("a\nb");
    EXPECT_TRUE(describe(ok).contains(QStringLiteral("a\\nb")));
    EXPECT_EQ(describe(other), idFor(other) + QStringLiteral(" QObject#other"));
    const QObject unnamed;
    EXPECT_EQ(describe(&unnamed), idFor(&unnamed) + QStringLiteral(" QObject"));
}

TEST(VariantToJson, ValueTypes)
{
    EXPECT_TRUE(variantToJson(QVariant()).isNull());
    EXPECT_EQ(variantToJson(QPoint(1, 2)).toObject().value(QStringLiteral("y")).toInt(), 2);
    EXPECT_EQ(variantToJson(QPointF(1.5, 2)).toObject().value(QStringLiteral("x")).toDouble(), 1.5);
    EXPECT_EQ(variantToJson(QSize(3, 4)).toObject().value(QStringLiteral("height")).toInt(), 4);
    EXPECT_EQ(variantToJson(QSizeF(3, 4.5)).toObject().value(QStringLiteral("height")).toDouble(),
              4.5);
    EXPECT_EQ(variantToJson(QRect(1, 2, 3, 4)).toObject().value(QStringLiteral("width")).toInt(),
              3);
    EXPECT_EQ(variantToJson(QRectF(1, 2, 3, 4.5))
                      .toObject()
                      .value(QStringLiteral("height"))
                      .toDouble(),
              4.5);
    EXPECT_EQ(variantToJson(QUrl(QStringLiteral("http://x/"))).toString(),
              QStringLiteral("http://x/"));
    EXPECT_EQ(variantToJson(QByteArray("raw")).toString(), QStringLiteral("raw"));
    EXPECT_EQ(variantToJson(42).toInt(), 42);
    EXPECT_EQ(variantToJson(QStringList{ QStringLiteral("a") }).toArray().size(), 1);
    // With no conversion, as QDebug prints it, or a placeholder that says why (design 0100).
    EXPECT_EQ(variantToJson(QVariant::fromValue(Opaque{ 1 })).toString(),
              QStringLiteral("<SondeTest::Opaque: no text form>"));
    EXPECT_EQ(variantToJson(QVariant::fromValue(Printable{ 3 })).toString(),
              QStringLiteral("Printable(3)"));
    EXPECT_EQ(variantToJson(QVariant(QDate(2026, 1, 2))).toString(), QStringLiteral("2026-01-02"));
}

TEST(VariantToJson, EnumsFlagsAndObjects)
{
    EXPECT_EQ(variantToJson(QVariant::fromValue(TestObject::Busy)).toString(),
              QStringLiteral("Busy"));
    // An enum value without a key is reported as its number.
    // Made from the int's bytes: compilers reject casting a constant out of the enum's range.
    const int noKey = 17;
    EXPECT_EQ(variantToJson(QVariant(QMetaType::fromType<TestObject::Mode>(), &noKey)).toInt(),
              noKey);
    EXPECT_EQ(variantToJson(
                      QVariant::fromValue(TestObject::Options(TestObject::Fast | TestObject::Safe)))
                      .toString(),
              QStringLiteral("Fast|Safe"));
    TestObject o(nullptr, QStringLiteral("o"));
    EXPECT_EQ(variantToJson(QVariant::fromValue(static_cast<QObject *>(&o))).toString(), idFor(&o));
    EXPECT_TRUE(variantToJson(QVariant::fromValue(static_cast<QObject *>(nullptr))).isNull());
    EXPECT_EQ(variantToJson(QVariant::fromValue(&o)).toString(), idFor(&o));
    EXPECT_TRUE(variantToJson(QVariant::fromValue(static_cast<TestObject *>(nullptr))).isNull());
    // Enums declared in a Q_NAMESPACE (here Qt::) resolve too.
    EXPECT_TRUE(variantToJson(QVariant::fromValue(Qt::AlignLeft))
                        .toString()
                        .startsWith(QStringLiteral("AlignLeft")));
    EXPECT_EQ(variantToJson(QVariant::fromValue(Qt::StrongFocus)).toString(),
              QStringLiteral("StrongFocus"));
}

TEST(VariantToJson, GadgetsAndContainers)
{
    const QJsonObject c = variantToJson(QVariant::fromValue(Coordinate{ 64.5, -22 })).toObject();
    EXPECT_EQ(c.value(QStringLiteral("latitude")).toDouble(), 64.5);
    EXPECT_EQ(c.value(QStringLiteral("longitude")).toDouble(), -22);
    EXPECT_TRUE(c.value(QStringLiteral("isValid")).toBool());

    // A gadget inside a gadget, and gadgets inside lists and maps, are converted too, not to null.
    const QJsonObject box = variantToJson(QVariant::fromValue(Box{ { 1, 2 }, 3 })).toObject();
    EXPECT_EQ(box.value(QStringLiteral("corner"))
                      .toObject()
                      .value(QStringLiteral("longitude"))
                      .toDouble(),
              2);
    EXPECT_EQ(box.value(QStringLiteral("size")).toDouble(), 3);
    const QVariantList list{ QVariantMap{
            { QStringLiteral("at"), QVariant::fromValue(Coordinate{ 5, 6 }) },
            { QStringLiteral("n"), 1 } } };
    const QJsonObject first = variantToJson(list).toArray().at(0).toObject();
    EXPECT_EQ(first.value(QStringLiteral("at"))
                      .toObject()
                      .value(QStringLiteral("latitude"))
                      .toDouble(),
              5);
    EXPECT_EQ(first.value(QStringLiteral("n")).toInt(), 1);
    const QJsonArray typed =
            variantToJson(QVariant::fromValue(QList<Coordinate>{ { 1, 2 }, { 3, 4 } })).toArray();
    ASSERT_EQ(typed.size(), 2);
    EXPECT_EQ(typed.at(1).toObject().value(QStringLiteral("latitude")).toDouble(), 3);
    const QVariantHash hash{ { QStringLiteral("k"), QUrl(QStringLiteral("http://x/")) } };
    EXPECT_EQ(variantToJson(hash).toObject().value(QStringLiteral("k")).toString(),
              QStringLiteral("http://x/"));
    EXPECT_EQ(variantToJson(QStringLiteral("text")).toString(), QStringLiteral("text"));

    // A value that holds itself ends in a placeholder.
    QJsonValue chain = variantToJson(QVariant::fromValue(Chain{ }));
    int depth = 0;
    while (chain.isObject()) {
        chain = chain.toObject().value(QStringLiteral("next"));
        ++depth;
    }
    EXPECT_EQ(depth, 16);
    EXPECT_EQ(chain.toString(), QStringLiteral("<SondeTest::Chain>"));
}

TEST(JsonToVariant, ReturnsTheValueOrWhyNot)
{
    const auto point =
            jsonToVariant(QJsonObject{ { QStringLiteral("x"), 1 }, { QStringLiteral("y"), 2 } },
                          QMetaType::fromType<QPoint>());
    ASSERT_TRUE(point);
    EXPECT_EQ(point->toPoint(), QPoint(1, 2));
    const auto bad = jsonToVariant(QJsonObject(), QMetaType::fromType<int>());
    ASSERT_FALSE(bad);
    EXPECT_TRUE(bad.error().message.contains(QStringLiteral("Cannot convert")));
}

TEST(JsonToVariant, Gadgets)
{
    QVariant v;
    QString error;
    ASSERT_TRUE(convert(
            QJsonObject{ { QStringLiteral("latitude"), 1.5 }, { QStringLiteral("longitude"), 2 } },
            QMetaType::fromType<Coordinate>(), &v, &error));
    EXPECT_EQ(v.value<Coordinate>().latitude, 1.5);
    EXPECT_EQ(v.value<Coordinate>().longitude, 2);

    // What variantToJson() gives can be passed back: the read-only isValid is skipped.
    const QJsonValue out = variantToJson(QVariant::fromValue(Box{ { 7, 8 }, 9 }));
    ASSERT_TRUE(convert(out, QMetaType::fromType<Box>(), &v, &error)) << error.toStdString();
    EXPECT_EQ(v.value<Box>().corner.longitude, 8);
    EXPECT_EQ(v.value<Box>().size, 9);

    EXPECT_FALSE(convert(QJsonObject{ { QStringLiteral("lat"), 1 } },
                         QMetaType::fromType<Coordinate>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("no property 'lat'"))) << error.toStdString();
    EXPECT_TRUE(error.contains(QStringLiteral("latitude, longitude, isValid")))
            << error.toStdString();
    EXPECT_FALSE(convert(QJsonObject{ { QStringLiteral("lat"), 1 } },
                         QMetaType::fromType<Coordinate>(), &v, nullptr));
    EXPECT_FALSE(convert(QJsonObject{ { QStringLiteral("latitude"), QJsonObject() } },
                         QMetaType::fromType<Coordinate>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("Cannot convert"))) << error.toStdString();
}

TEST(JsonToVariant, Conversions)
{
    QVariant v;
    QString error;
    const QJsonObject geo{ { QStringLiteral("x"), 1 },
                           { QStringLiteral("y"), 2 },
                           { QStringLiteral("width"), 3 },
                           { QStringLiteral("height"), 4 } };
    ASSERT_TRUE(convert(geo, QMetaType::fromType<QPoint>(), &v, &error));
    EXPECT_EQ(v.toPoint(), QPoint(1, 2));
    ASSERT_TRUE(convert(geo, QMetaType::fromType<QPointF>(), &v, &error));
    EXPECT_EQ(v.toPointF(), QPointF(1, 2));
    ASSERT_TRUE(convert(geo, QMetaType::fromType<QSize>(), &v, &error));
    EXPECT_EQ(v.toSize(), QSize(3, 4));
    ASSERT_TRUE(convert(geo, QMetaType::fromType<QSizeF>(), &v, &error));
    EXPECT_EQ(v.toSizeF(), QSizeF(3, 4));
    ASSERT_TRUE(convert(geo, QMetaType::fromType<QRect>(), &v, &error));
    EXPECT_EQ(v.toRect(), QRect(1, 2, 3, 4));
    ASSERT_TRUE(convert(geo, QMetaType::fromType<QRectF>(), &v, &error));
    EXPECT_EQ(v.toRectF(), QRectF(1, 2, 3, 4));
    ASSERT_TRUE(convert(QJsonArray{ 1 }, QMetaType::fromType<QVariant>(), &v, &error));
    EXPECT_EQ(v.toList().size(), 1);

    ASSERT_TRUE(convert(QStringLiteral("hi"), QMetaType::fromType<QString>(), &v, &error));
    EXPECT_EQ(v.toString(), QStringLiteral("hi"));
    ASSERT_TRUE(convert(3, QMetaType::fromType<int>(), &v, &error));
    EXPECT_EQ(v.metaType(), QMetaType::fromType<int>());
    ASSERT_TRUE(convert(QStringLiteral("12"), QMetaType::fromType<int>(), &v, &error));
    EXPECT_EQ(v.toInt(), 12);
    EXPECT_FALSE(convert(QJsonObject(), QMetaType::fromType<int>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("Cannot convert")));
    EXPECT_FALSE(convert(QJsonObject(), QMetaType::fromType<int>(), &v, nullptr));
}

TEST(JsonToVariant, EnumsFlagsAndObjects)
{
    QVariant v;
    QString error;
    ASSERT_TRUE(
            convert(QStringLiteral("Broken"), QMetaType::fromType<TestObject::Mode>(), &v, &error));
    EXPECT_EQ(v.value<TestObject::Mode>(), TestObject::Broken);
    ASSERT_TRUE(convert(QStringLiteral("Fast|Safe"), QMetaType::fromType<TestObject::Options>(), &v,
                        &error));
    EXPECT_EQ(v.value<TestObject::Options>(),
              TestObject::Options(TestObject::Fast | TestObject::Safe));
    EXPECT_FALSE(
            convert(QStringLiteral("Weird"), QMetaType::fromType<TestObject::Mode>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("not a valid")));
    EXPECT_FALSE(
            convert(QStringLiteral("Weird"), QMetaType::fromType<TestObject::Mode>(), &v, nullptr));
    ASSERT_TRUE(convert(1, QMetaType::fromType<TestObject::Mode>(), &v, &error));

    auto *target = new TestObject(QCoreApplication::instance(), QStringLiteral("jsonTarget"));
    ASSERT_TRUE(
            convert(QStringLiteral("jsonTarget"), QMetaType::fromType<QObject *>(), &v, &error));
    EXPECT_EQ(v.value<QObject *>(), target);
    ASSERT_TRUE(
            convert(QStringLiteral("jsonTarget"), QMetaType::fromType<TestObject *>(), &v, &error));
    EXPECT_EQ(v.value<TestObject *>(), target);
    ASSERT_TRUE(convert(QJsonValue::Null, QMetaType::fromType<QObject *>(), &v, &error));
    EXPECT_EQ(v.value<QObject *>(), nullptr);
    EXPECT_FALSE(convert(QStringLiteral("nobody"), QMetaType::fromType<QObject *>(), &v, &error));

    auto *plain = new QObject(QCoreApplication::instance());
    plain->setObjectName(QStringLiteral("plainTarget"));
    EXPECT_FALSE(convert(QStringLiteral("plainTarget"), QMetaType::fromType<TestObject *>(), &v,
                         &error));
    EXPECT_TRUE(error.contains(QStringLiteral("is not a")));
    EXPECT_FALSE(convert(QStringLiteral("plainTarget"), QMetaType::fromType<TestObject *>(), &v,
                         nullptr));
    delete plain;
    delete target;
}

// Design 0092: a missing field isn't 0, and a value that isn't an object isn't empty.
TEST(JsonToVariant, GeometryNeedsEveryField)
{
    QVariant v;
    QString error;
    const QJsonObject onlyX{ { QStringLiteral("x"), 10 } };
    for (const QMetaType type : { QMetaType::fromType<QRect>(), QMetaType::fromType<QRectF>(),
                                  QMetaType::fromType<QPoint>(), QMetaType::fromType<QPointF>() }) {
        EXPECT_FALSE(convert(onlyX, type, &v, &error)) << type.name();
        EXPECT_TRUE(error.contains(QStringLiteral("'y' is missing"))) << error.toStdString();
    }
    EXPECT_FALSE(convert(onlyX, QMetaType::fromType<QSize>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("'width' is missing"))) << error.toStdString();
    const QJsonObject text{ { QStringLiteral("x"), QStringLiteral("10") },
                            { QStringLiteral("y"), 2 } };
    EXPECT_FALSE(convert(text, QMetaType::fromType<QPoint>(), &v, &error));
    for (const QJsonValue &notAnObject :
         { QJsonValue(QJsonArray{ 10, 20 }), QJsonValue(QStringLiteral("10,20")) }) {
        EXPECT_FALSE(convert(notAnObject, QMetaType::fromType<QPoint>(), &v, &error));
        EXPECT_TRUE(error.contains(QStringLiteral("Cannot convert"))) << error.toStdString();
        EXPECT_TRUE(error.contains(QStringLiteral("x and y"))) << error.toStdString();
    }
}

TEST(JsonToVariant, OutOfRangeIntegersAreRejected)
{
    QVariant v;
    QString error;
    const QJsonObject huge{ { QStringLiteral("x"), 1e20 },
                            { QStringLiteral("y"), 0 },
                            { QStringLiteral("width"), 1 },
                            { QStringLiteral("height"), -1e20 } };
    EXPECT_FALSE(convert(huge, QMetaType::fromType<QPoint>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("'x' is out of range")));
    EXPECT_FALSE(convert(huge, QMetaType::fromType<QSize>(), &v, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("'height'")));
    EXPECT_FALSE(convert(huge, QMetaType::fromType<QRect>(), &v, nullptr));
    // Floating-point geometry has no such limit.
    EXPECT_TRUE(convert(huge, QMetaType::fromType<QPointF>(), &v, &error));
    // The limits themselves are fine.
    const QJsonObject edge{ { QStringLiteral("x"), 2147483647.0 },
                            { QStringLiteral("y"), -2147483648.0 } };
    ASSERT_TRUE(convert(edge, QMetaType::fromType<QPoint>(), &v, &error));
    EXPECT_EQ(v.toPoint(), QPoint(2147483647, -2147483647 - 1));
}

// Design 0092: within a budget, a long string, list or map is cut, and says how long it was.
TEST(VariantToJson, ABudgetCutsLongValues)
{
    using ObjectTree::ValueBudget;
    {
        ValueBudget budget;
        const QString text = variantToJson(QString(5000, QLatin1Char('a')), budget).toString();
        EXPECT_TRUE(text.startsWith(QString(ValueBudget::kMaxChars, QLatin1Char('a'))));
        EXPECT_TRUE(text.endsWith(QStringLiteral("\u2026 (5000 characters)")))
                << text.toStdString();
        EXPECT_TRUE(budget.wasCut());
    }
    {
        ValueBudget budget;
        const QString text = variantToJson(QByteArray(9000, 'b'), budget).toString();
        EXPECT_EQ(text.size(),
                  ValueBudget::kMaxChars + QStringLiteral("\u2026 (9000 bytes)").size());
        EXPECT_TRUE(text.endsWith(QStringLiteral("\u2026 (9000 bytes)"))) << text.toStdString();
    }
    {
        ValueBudget budget;
        QVariantList list;
        for (int i = 0; i < 10000; ++i)
            list << i;
        const QJsonArray a = variantToJson(list, budget).toArray();
        ASSERT_EQ(a.size(), ValueBudget::kMaxElements + 1);
        EXPECT_EQ(a.at(199).toInt(), 199);
        EXPECT_EQ(a.last().toString(), QStringLiteral("\u2026 9800 more"));
    }
    {
        ValueBudget budget;
        QVariantMap map;
        for (int i = 0; i < 300; ++i)
            map.insert(QStringLiteral("k%1").arg(i, 3, 10, QLatin1Char('0')), i);
        const QJsonObject o = variantToJson(map, budget).toObject();
        EXPECT_EQ(o.size(), ValueBudget::kMaxElements + 1);
        EXPECT_EQ(o.value(QStringLiteral("\u2026")).toString(), QStringLiteral("100 more"));
    }
    {
        // Short values aren't cut, and the public conversion has no budget at all.
        ValueBudget budget;
        EXPECT_EQ(variantToJson(QStringLiteral("short"), budget).toString(),
                  QStringLiteral("short"));
        EXPECT_EQ(variantToJson(QVariantList{ 1, 2 }, budget).toArray().size(), 2);
        EXPECT_FALSE(budget.wasCut());
        EXPECT_EQ(variantToJson(QString(5000, QLatin1Char('a'))).toString().size(), 5000);
    }
}

// Design 0092: once a reply has a megabyte of values, later ones aren't read.
TEST(VariantToJson, AFullReplyReadsNoMore)
{
    using ObjectTree::ValueBudget;
    ValueBudget budget;
    const QString chunk(ValueBudget::kMaxChars, QLatin1Char('c'));
    int values = 0;
    while (!budget.full()) {
        ASSERT_EQ(variantToJson(chunk, budget).toString(), chunk);
        ASSERT_LT(++values, 1000);
    }
    EXPECT_EQ(variantToJson(42, budget).toString(), ObjectTree::notReadValue());
    EXPECT_TRUE(budget.wasCut());
}
