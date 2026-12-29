// layout_explain.

#include "guifixture.h"

#include <sonde/objecttree.h>

#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QLabel>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The structured result of layout_explain for @p spec.
QJsonObject layoutOf(LocalClient *client, const QString &spec)
{
    return client
            ->callTool(QStringLiteral("layout_explain"), { { QStringLiteral("object"), spec } })
            .value(QStringLiteral("structuredContent"))
            .toObject();
}

/// @brief The notes of a layout result, joined.
QString notesOf(const QJsonObject &info)
{
    QStringList notes;
    for (const auto &n : info.value(QStringLiteral("notes")).toArray())
        notes << n.toString();
    return notes.join(QStringLiteral("; "));
}

} // namespace

TEST_F(GuiTest, WidgetLayoutFacts)
{
    const QJsonObject b = layoutOf(client.get(), QStringLiteral("button"));
    EXPECT_TRUE(b.contains(QStringLiteral("sizeHint")));
    EXPECT_EQ(b.value(QStringLiteral("sizePolicy"))
                      .toObject()
                      .value(QStringLiteral("vertical"))
                      .toString(),
              QStringLiteral("Fixed"));
    EXPECT_GE(b.value(QStringLiteral("inLayout")).toObject().value(QStringLiteral("index")).toInt(),
              0);
    EXPECT_TRUE(b.value(QStringLiteral("inLayout"))
                        .toObject()
                        .value(QStringLiteral("object"))
                        .toString()
                        .contains(QStringLiteral("QVBoxLayout")));
    EXPECT_TRUE(notesOf(b).isEmpty()) << notesOf(b).toStdString();

    // An overlay that the layout doesn't manage, stacked above the button.
    auto *overlay = new QWidget(form.get());
    overlay->setObjectName(QStringLiteral("overlay"));
    overlay->setGeometry(button->geometry());
    overlay->show();
    const QJsonObject covered = layoutOf(client.get(), QStringLiteral("button"));
    EXPECT_TRUE(covered.value(QStringLiteral("siblingsAbove"))
                        .toArray()
                        .first()
                        .toString()
                        .contains(QStringLiteral("#overlay")));
    EXPECT_TRUE(notesOf(covered).contains(QStringLiteral("overlapped by widgets")))
            << notesOf(covered).toStdString();
    EXPECT_TRUE(layoutOf(client.get(), QStringLiteral("overlay"))
                        .value(QStringLiteral("inLayout"))
                        .toObject()
                        .value(QStringLiteral("note"))
                        .toString()
                        .contains(QStringLiteral("not managed")));

    // Squeezed below what its text needs.
    edit->setText(QStringLiteral("a long line of text"));
    auto *squeezed = new QLabel(QStringLiteral("a label whose text is far too long"));
    squeezed->setObjectName(QStringLiteral("squeezed"));
    squeezed->setFixedWidth(20);
    form->layout()->addWidget(squeezed);
    const QString notes = notesOf(layoutOf(client.get(), QStringLiteral("squeezed")));
    EXPECT_TRUE(notes.contains(QStringLiteral("smaller than its minimumSizeHint")))
            << notes.toStdString();
    // setFixedWidth() holds the width only, both ways, and the note says which (one held in
    // its height only was once called "held at its minimumSize").
    EXPECT_TRUE(notes.contains(QStringLiteral("held at its maximum width (20)")))
            << notes.toStdString();
    EXPECT_TRUE(notes.contains(QStringLiteral("held at its minimum width (20)")))
            << notes.toStdString();
    EXPECT_FALSE(notes.contains(QStringLiteral("height"))) << notes.toStdString();
    // And who set it: the widget, as its layout can't (design note in limitSetBy()).
    EXPECT_TRUE(notes.contains(QStringLiteral("held at its minimum width (20), set on the "
                                              "widget, not by a layout: setMinimumWidth(), "
                                              "setFixedWidth() or a .ui file")))
            << notes.toStdString();

    EXPECT_TRUE(notesOf(layoutOf(client.get(), QStringLiteral("hiddenLabel")))
                        .contains(QStringLiteral("hidden")));

    // The findings lead, as `$message`.
    const QString t = text(QStringLiteral("layout_explain"),
                           { { QStringLiteral("object"), QStringLiteral("squeezed") } });
    EXPECT_TRUE(t.split(QLatin1Char('\n')).value(0).contains(QStringLiteral("minimumSizeHint")))
            << t.toStdString();
    EXPECT_TRUE(text(QStringLiteral("layout_explain"),
                     { { QStringLiteral("object"), QStringLiteral("QShortcut") } })
                        .contains(QStringLiteral("is not a widget or Qt Quick item")));
}

TEST_F(GuiTest, AMinimumItsOwnLayoutSetsIsSaidToBeTheLayouts)
{
    // A box whose layout holds it at the minimum its contents need, as a sizeConstraint does.
    // It is in no layout of the form's, so nothing gives it more.
    auto *box = new QWidget(form.get());
    box->setObjectName(QStringLiteral("box"));
    auto *inner = new QVBoxLayout(box);
    inner->setSizeConstraint(QLayout::SetMinimumSize);
    inner->addWidget(new QLabel(QStringLiteral("a label that needs some room")));
    inner->activate();
    box->resize(box->minimumSize());
    box->show();
    QCoreApplication::processEvents();
    ASSERT_EQ(box->size(), box->minimumSize());
    const QString notes = notesOf(layoutOf(client.get(), QStringLiteral("box")));
    EXPECT_TRUE(notes.contains(QStringLiteral("set by its own layout's sizeConstraint")))
            << notes.toStdString();
    EXPECT_FALSE(notes.contains(QStringLiteral("set on the widget"))) << notes.toStdString();
}

TEST_F(GuiTest, WidgetsDrawnOverFromAnotherSubtreeAreListed)
{
    // A form with a panel laid over part of it: the panel is a later child of the form's
    // parent, not a sibling of the fields, but it covers one of them.
    QWidget window;
    window.resize(300, 200);
    auto *sheet = new QWidget(&window);
    sheet->setGeometry(0, 0, 300, 200);
    auto *nameField = new QLineEdit(sheet);
    nameField->setObjectName(QStringLiteral("nameField"));
    nameField->setGeometry(10, 10, 120, 24);
    auto *city = new QLineEdit(sheet);
    city->setObjectName(QStringLiteral("cityField"));
    city->setGeometry(10, 100, 120, 24);
    auto *overlay = new QFrame(&window);
    overlay->setObjectName(QStringLiteral("busyPanel"));
    overlay->setGeometry(0, 0, 300, 50);
    auto *spinner = new QLabel(QStringLiteral("Loading..."), overlay);
    spinner->setObjectName(QStringLiteral("busyText"));
    spinner->setGeometry(5, 5, 100, 30);
    // Below the panel's bounds, so clipped away: it covers nothing.
    auto *clipped = new QLabel(QStringLiteral("cut off"), overlay);
    clipped->setObjectName(QStringLiteral("clippedText"));
    clipped->setGeometry(5, 95, 100, 30);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    const QJsonObject covered = layoutOf(client.get(), QStringLiteral("nameField"));
    const QStringList above =
            covered.value(QStringLiteral("siblingsAbove")).toVariant().toStringList();
    ASSERT_EQ(above.size(), 2) << QJsonDocument(covered).toJson().toStdString();
    EXPECT_TRUE(above.at(0).contains(QStringLiteral("#busyPanel")));
    EXPECT_TRUE(above.at(1).contains(QStringLiteral("#busyText")));
    EXPECT_TRUE(notesOf(covered).contains(QStringLiteral("overlapped by widgets")));
    const QJsonObject clear = layoutOf(client.get(), QStringLiteral("cityField"));
    EXPECT_TRUE(clear.value(QStringLiteral("siblingsAbove")).toArray().isEmpty())
            << QJsonDocument(clear).toJson().toStdString();
}

TEST_F(GuiTest, WidgetInANestedLayoutIsInThatLayout)
{
    // QLayout::indexOf() doesn't look in child layouts: a field in a form inside the
    // window's box layout was once said to be "not managed by its parent's layout".
    QWidget window;
    auto *outer = new QVBoxLayout(&window);
    auto *title = new QLabel(QStringLiteral("Order"));
    title->setObjectName(QStringLiteral("orderTitle"));
    outer->addWidget(title);
    auto *fields = new QFormLayout;
    fields->setObjectName(QStringLiteral("orderFields"));
    outer->addLayout(fields);
    auto *coupon = new QLineEdit;
    coupon->setObjectName(QStringLiteral("couponField"));
    fields->addRow(QStringLiteral("Coupon"), coupon);
    auto *row = new QHBoxLayout;
    row->setObjectName(QStringLiteral("quantityRow"));
    fields->addRow(QStringLiteral("Quantity"), row);
    auto *quantity = new QLineEdit;
    quantity->setObjectName(QStringLiteral("quantityField"));
    row->addWidget(quantity);
    auto *loose = new QLabel(QStringLiteral("loose"), &window);
    loose->setObjectName(QStringLiteral("looseLabel"));
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    const auto inLayoutOf = [this](const QString &spec) {
        return layoutOf(client.get(), spec).value(QStringLiteral("inLayout")).toObject();
    };
    const QJsonObject inForm = inLayoutOf(QStringLiteral("couponField"));
    EXPECT_TRUE(inForm.value(QStringLiteral("object"))
                        .toString()
                        .contains(QStringLiteral("QFormLayout#orderFields")))
            << QJsonDocument(inForm).toJson().toStdString();
    EXPECT_EQ(inForm.value(QStringLiteral("index")).toInt(), fields->indexOf(coupon));
    EXPECT_FALSE(inForm.contains(QStringLiteral("note")));

    // Two layouts down.
    const QJsonObject inRow = inLayoutOf(QStringLiteral("quantityField"));
    EXPECT_TRUE(inRow.value(QStringLiteral("object"))
                        .toString()
                        .contains(QStringLiteral("QHBoxLayout#quantityRow")))
            << QJsonDocument(inRow).toJson().toStdString();
    EXPECT_EQ(inRow.value(QStringLiteral("index")).toInt(), 0);
    EXPECT_FALSE(inRow.contains(QStringLiteral("note")));

    // In the outer layout itself, and in none.
    const QJsonObject inOuter = inLayoutOf(QStringLiteral("orderTitle"));
    EXPECT_TRUE(inOuter.value(QStringLiteral("object"))
                        .toString()
                        .contains(QStringLiteral("QVBoxLayout")));
    EXPECT_EQ(inOuter.value(QStringLiteral("index")).toInt(), 0);
    const QJsonObject inNone = inLayoutOf(QStringLiteral("looseLabel"));
    EXPECT_EQ(inNone.value(QStringLiteral("index")).toInt(), -1);
    EXPECT_TRUE(inNone.value(QStringLiteral("note"))
                        .toString()
                        .contains(QStringLiteral("not managed")));
}

TEST_F(GuiTest, QuickItemsDrawnOverFromAnotherSubtreeAreListed)
{
    // Two labels, each in a marker of its own (as map items or delegates are), drawn over
    // each other: not siblings, but the later one still covers the first.
    QQmlComponent component(&engine);
    component.setData(
            "import QtQuick\nItem { width: 300; height: 100\n"
            "  Item { x: 10; y: 10\n"
            "    Text { objectName: 'first'; text: 'DH8D 1 waiting'; width: 100; height: 20 } }\n"
            "  Item { x: 60; y: 10\n"
            "    Item { Text { objectName: 'second'; text: 'A320 2 waiting'; width: 100;"
            " height: 20 } } }\n"
            "  Item { x: 200; y: 10\n"
            "    Text { objectName: 'apart'; text: 'B77W 1'; width: 60; height: 20 } }\n"
            "  Item { x: 10; y: 10; width: 100; height: 20 } }",
            QUrl());
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(root.get())->setParentItem(quick->contentItem());

    const QJsonObject first = layoutOf(client.get(), QStringLiteral("first"));
    const QJsonArray above = first.value(QStringLiteral("itemsAbove")).toArray();
    ASSERT_EQ(above.size(), 1) << QJsonDocument(first).toJson().toStdString();
    EXPECT_TRUE(above.at(0).toString().contains(QStringLiteral("#second")));
    EXPECT_TRUE(notesOf(first).contains(QStringLiteral("overlapped by items")));
    // The later one is drawn on top, so nothing covers it; an empty Item over the first (no
    // contents) doesn't count, and a label clear of both isn't covered.
    EXPECT_TRUE(layoutOf(client.get(), QStringLiteral("second"))
                        .value(QStringLiteral("itemsAbove"))
                        .toArray()
                        .isEmpty());
    EXPECT_TRUE(layoutOf(client.get(), QStringLiteral("apart"))
                        .value(QStringLiteral("itemsAbove"))
                        .toArray()
                        .isEmpty());
}

TEST_F(GuiTest, QuickLayoutFacts)
{
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nItem { width: 200; height: 100\n"
                      "  Item { objectName: 'frame'; width: 50; height: 50; clip: true\n"
                      "    Rectangle { objectName: 'wide'; x: 25; width: 100; height: 20 } }\n"
                      "  Rectangle { objectName: 'anchored'; anchors.fill: parent; "
                      "anchors.margins: 5; z: -1 }\n"
                      "  Rectangle { objectName: 'cover'; width: 60; height: 60; opacity: 0 }\n"
                      "  Item { objectName: 'empty' } }",
                      QUrl());
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(root.get())->setParentItem(quick->contentItem());

    const QJsonObject wide = layoutOf(client.get(), QStringLiteral("wide"));
    EXPECT_EQ(wide.value(QStringLiteral("clipping"))
                      .toObject()
                      .value(QStringLiteral("visibleFraction"))
                      .toDouble(),
              0.25);
    EXPECT_TRUE(notesOf(wide).contains(QStringLiteral("cut off by an ancestor")))
            << notesOf(wide).toStdString();
    EXPECT_TRUE(notesOf(wide).contains(QStringLiteral("extends outside its parent")))
            << notesOf(wide).toStdString();

    const QJsonObject anchored = layoutOf(client.get(), QStringLiteral("anchored"));
    EXPECT_TRUE(
            anchored.value(QStringLiteral("anchors")).toObject().contains(QStringLiteral("fill")));
    EXPECT_EQ(anchored.value(QStringLiteral("anchors"))
                      .toObject()
                      .value(QStringLiteral("margins"))
                      .toDouble(),
              5);
    // z: -1, so the frame, the cover and the empty item are all above it; the visible, overlapping ones count.
    EXPECT_FALSE(anchored.value(QStringLiteral("itemsAbove")).toArray().isEmpty());

    EXPECT_TRUE(notesOf(layoutOf(client.get(), QStringLiteral("cover")))
                        .contains(QStringLiteral("still takes input")));
    EXPECT_TRUE(notesOf(layoutOf(client.get(), QStringLiteral("empty")))
                        .contains(QStringLiteral("has no size")));
}
