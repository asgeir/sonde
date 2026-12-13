#pragma once

/// @file objectspec_p.h
/// @brief Private: an object spec made from an object, the other way from
///        ObjectTree::find(), for recording (design 0035); and the notes find()
///        writes when a spec matched more than one object (design 0037).

#include <sonde/global.h>

#include <QtCore/QString>

#include <functional>

QT_BEGIN_NAMESPACE
class QObject;
QT_END_NAMESPACE

namespace Sonde::ObjectTree {

/// @brief The shortest spec that finds @p object and no other, from what survives a
///        restart: `#objectName`, `Class#objectName`, `Class[text=...]` (or `title`,
///        `placeholderText`, `accessibleName`), or a path below the nearest ancestor
///        that has one of those. Never an `@0x` id. Empty if there is none.
SONDE_CORE_EXPORT QString uniqueSpecFor(const QObject *object);

/// @brief Why @p spec can never match anything, because it doesn't parse or is empty;
///        empty if it parses. Checks only the form, not whether anything matches
///        (design 0092).
SONDE_CORE_EXPORT QString specError(const QString &spec);

/// @brief The name of @p object's thread if it isn't the calling thread's ("an unnamed
///        thread" for one without a name), else empty (design 0059). Any thread.
SONDE_CORE_EXPORT QString threadOf(const QObject *object);

/// @brief The parent @p object is shown under in the tree: a Qt Quick item's visual
///        parent, else its QObject parent.
SONDE_CORE_EXPORT QObject *treeParent(const QObject *object);

/// @brief While one exists on this thread, find() tells its sink about each part of
///        a spec that matched more than one object, as a sentence for the caller
///        (design 0037). The server makes one around each tool handler. They nest:
///        the newest one gets the notes.
class SONDE_CORE_EXPORT MatchNotes
{
public:
    /// @brief The function given each note, with the spec part and the id of the object it
    ///        chose, so that a note already given can be left out (design 0100).
    using Sink =
            std::function<void(const QString &note, const QString &part, const QString &chosen)>;
    /// @brief Sends this thread's notes to @p sink until destroyed.
    explicit MatchNotes(Sink sink);
    /// @brief Gives the notes back to the one this replaced, if any.
    ~MatchNotes();
    Q_DISABLE_COPY_MOVE(MatchNotes)

    /// @brief Gives @p note, about spec part @p part which chose @p chosen, to this
    ///        thread's newest MatchNotes; dropped if there is none.
    static void report(const QString &note, const QString &part, const QString &chosen);

private:
    MatchNotes *m_previous; ///< The one this replaced on this thread.
    Sink m_sink; ///< Where the notes go.
};

} // namespace Sonde::ObjectTree
