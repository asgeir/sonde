#pragma once

/// @file objecttree.h
/// @brief Sonde::ObjectTree: the application's object tree, object specs and
///        QVariant/JSON conversion.

#include <sonde/expected.h>
#include <sonde/types.h>

#include <QtCore/QObject>
#include <QtCore/QVariant>

/// @brief Process-wide view of the application's object tree, used by the
///        introspection tools and by tools that target objects (clicks, screenshots).
///
/// The tree starts at a set of roots (by default the QCoreApplication) and
/// descends through QObject::children(). Integrations (Sonde::Gui, Widgets,
/// Quick) add roots such as top-level windows, and replace the children of
/// objects whose visual children differ from their QObject children (e.g.
/// QQuickItem::childItems()).
///
/// Object specs, as accepted by find():
/// | Spec                                  | Meaning |
/// |---------------------------------------|---------|
/// | `@0x7f8e4c00a0`                       | an id previously returned by idFor() or the tools |
/// | `@0x7f8e4c00a0~2`                     | the same, for a later object at an address used before |
/// | `okButton`                            | first object whose objectName or class is okButton |
/// | `QPushButton#ok`                      | class (inherits) and objectName |
/// | `#ok`                                 | objectName only |
/// | `QPushButton[text=OK]`                | class plus property value (also `[text=OK]`) |
/// | `mainWindow/QPushButton[text=Save]`   | path; each segment is searched below the previous match |
///
/// Not thread-safe; use from the GUI thread.
namespace Sonde::ObjectTree {

/// @brief Returns additional root objects.
using RootsProvider = std::function<QObjectList()>;
/// @brief Returns the children of an object, or std::nullopt to fall through
///        to the next provider and finally QObject::children().
using ChildrenProvider = std::function<std::optional<QObjectList>(QObject *)>;

/// @brief Registers (or, for an existing @p key, replaces) a roots provider. An empty
///        @p provider removes the one under @p key.
SONDE_CORE_EXPORT void addRootsProvider(const QString &key, RootsProvider provider);
/// @brief Registers (or, for an existing @p key, replaces) a children provider. An empty
///        @p provider removes the one under @p key.
SONDE_CORE_EXPORT void addChildrenProvider(const QString &key, ChildrenProvider provider);
/// @brief Removes the roots provider under @p key, if there is one (design 0102).
SONDE_CORE_EXPORT void removeRootsProvider(const QString &key);
/// @brief Removes the children provider under @p key, if there is one (design 0102).
SONDE_CORE_EXPORT void removeChildrenProvider(const QString &key);

/// @brief Returns extra "name: value" lines object_inspect shows for an object
///        (e.g. the QML file it was declared in), or none.
using InspectProvider = std::function<QStringList(const QObject *)>;
/// @brief Registers (or, for an existing @p key, replaces) an inspect provider. An empty
///        @p provider removes the one under @p key.
SONDE_CORE_EXPORT void addInspectProvider(const QString &key, InspectProvider provider);
/// @brief Removes the inspect provider under @p key, if there is one (design 0102).
SONDE_CORE_EXPORT void removeInspectProvider(const QString &key);
/// @brief The extra lines every inspect provider gives for @p object.
SONDE_CORE_EXPORT QStringList inspectLines(const QObject *object);

/// @brief Returns why @p object isn't shown though its `visible` property says it is (e.g.
///        "released by its view" for a delegate a Qt Quick view let go, design 0108), or an
///        empty string. Called only for objects of the GUI thread.
using HiddenProvider = std::function<QString(const QObject *)>;
/// @brief Registers (or, for an existing @p key, replaces) a hidden provider (design 0108).
///        An empty @p provider removes the one under @p key.
SONDE_CORE_EXPORT void addHiddenProvider(const QString &key, HiddenProvider provider);
/// @brief Removes the hidden provider under @p key, if there is one (design 0108).
SONDE_CORE_EXPORT void removeHiddenProvider(const QString &key);
/// @brief Why @p object isn't shown: "hidden" when its `visible` property is false, else
///        the first hidden provider's reason; empty when it is shown, or isn't the calling
///        thread's (design 0108).
SONDE_CORE_EXPORT QString hiddenReason(const QObject *object);

/// @brief All roots, without duplicates; always includes the application object.
SONDE_CORE_EXPORT QObjectList roots();
/// @brief The children of @p object according to the providers.
SONDE_CORE_EXPORT QObjectList children(QObject *object);

/// @brief The id of @p object ("@0x..."), accepted by find().
///
/// The id is the object's address, and stays the same while the object lives. Sonde
/// remembers each address it has named, so another object made later at the same
/// address gets another id: the address with a suffix, "@0x...~2". Thread-safe.
SONDE_CORE_EXPORT QString idFor(const QObject *object);
/// @brief Resolves an object spec (see the namespace documentation).
///
/// Ids are only accepted for objects currently reachable from the roots, or
/// held by a readable QObject-pointer property (or a list of them) of such an
/// object, up to three properties away, so a stale id never dereferences a
/// dangling pointer. The id of an object that has been destroyed is refused, even when
/// another object is at its address now.
/// @return The object, or a failure that says why nothing matched.
SONDE_CORE_EXPORT Expected<QObject *> find(const QString &spec);
/// @brief Whether @p object is reachable from the roots (and therefore safe to use).
SONDE_CORE_EXPORT bool contains(const QObject *object);

/// @brief Whether @p object is of class @p className or inherits it.
///
/// Like QObject::inherits(), but a QML type also matches by the name it has
/// in QML: Qt names the class of a type written in QML `ControlPanel_QMLTYPE_11`
/// (or `ControlPanel_QML_3`), with a number that changes from run to run, and
/// "ControlPanel" matches it.
SONDE_CORE_EXPORT bool isOfClass(const QObject *object, QStringView className);

/// @brief One-line summary: `@id Class#name text="..." (hidden) (disabled)`.
SONDE_CORE_EXPORT QString describe(const QObject *object);

/// @brief Short summary that doesn't change with the object's state: `@id Class#name`.
SONDE_CORE_EXPORT QString describeBrief(const QObject *object);

/// @brief Converts a QVariant to JSON.
///
/// Handles geometry types ({x, y, width, height}), URLs, byte arrays, enums and
/// flags (as key names), QObject pointers (as ids), model indexes (as the cell
/// object_invoke takes, `{"row", "column", "parent", "model"}`, or null when invalid) and
/// selections (as a list of `{"top", "left", "bottom", "right", "parent", "model"}`
/// ranges, at most 50; design 0082), gadgets (Q_GADGET types such
/// as QGeoCoordinate, as an object of their readable properties), sequential and
/// associative containers (as arrays and objects, each element converted by these
/// rules), JavaScript values such as a QML `property var` (as what they hold,
/// once the Quick integration is installed) and everything QJsonValue::fromVariant() supports; other types fall back
/// to their string form or "<TypeName>". Containers and gadgets nested more than
/// 16 deep also become "<TypeName>", so a value that contains itself ends.
SONDE_CORE_EXPORT QJsonValue variantToJson(const QVariant &value);
/// @brief Converts JSON to a QVariant of type @p type (the inverse of variantToJson()).
///
/// A gadget is built from an object: its default value, with each key written to
/// the property of that name. Read-only properties are skipped, and a key that
/// names no property fails.
/// @param json The value to convert.
/// @param type The target meta type.
/// @return The converted value, or a failure that says why it couldn't be converted.
SONDE_CORE_EXPORT Expected<QVariant> jsonToVariant(const QJsonValue &json, QMetaType type);

} // namespace Sonde::ObjectTree
