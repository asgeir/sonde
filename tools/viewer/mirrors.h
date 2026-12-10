#pragma once

/// @file mirrors.h
/// @brief Mirrors: the viewer's copies of the application's objects, which its windows read
///        as they would the objects themselves (design 0071).

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtCore/QVariantMap>
#include <QtQml/QQmlPropertyMap>

#include <functional>

#include "remotemodel.h"

namespace Sonde::Viewer {

class DaemonClient;

/// @brief One object of the application: its properties, read with object_inspect and
///        written with object_set.
///
/// QML reads `target.count` from it as from the object. Its objectName is the object's;
/// a property whose name QQmlPropertyMap keeps for itself (objectName, or one of its
/// methods) is left out, and listed by describe().
class Mirror : public QQmlPropertyMap
{
    Q_OBJECT
public:
    /// @brief A mirror of the object @p spec (its id in the application), which @p origin
    ///        found there, read and written through @p client.
    Mirror(QString spec, QString origin, DaemonClient *client, QObject *parent);

    /// @brief The object's id in the application.
    QString spec() const { return m_spec; }
    /// @brief The spec that found the object, to find it again in a restarted application.
    QString origin() const { return m_origin; }
    /// @brief The object's id in the application is now @p spec (it was found again).
    void setSpec(const QString &spec) { m_spec = spec; }
    /// @brief The object's class in the application.
    QString className() const { return m_className; }

    /// @brief Takes object_inspect's structured content @p structure as the object's state.
    void update(const QJsonObject &structure);

    /// @brief What the `sonde` object's describe() answers for this mirror: the object's
    ///        class, and each declaring class with its properties, as describe() gives them
    ///        for a live object (Sonde::Quick calls it by name).
    Q_INVOKABLE QVariantMap sondeDescribe() const;
    /// @brief What the `sonde` object's model() answers for this mirror: a copy of the
    ///        application's model (the object, or the model of the view it is) with the roles
    ///        @p roles, read with model_read at the mirror's rate. One per set of roles; it
    ///        stays empty if the object has no model, and the window's log says why.
    Q_INVOKABLE QObject *sondeModel(const QStringList &roles);
    /// @brief The models sondeModel() made.
    QList<RemoteModel *> models() const { return m_models; }

    /// @brief Writes failed, newest last, for the window's log: "count: why".
    QStringList failedWrites() const { return m_failedWrites; }
    /// @brief Makes every property read-only, saying @p why a write fails, or writable
    ///        again with an empty @p why: the viewer's session is below the full profile
    ///        (design 0081).
    void setReadOnly(const QString &why) { m_readOnly = why; }

Q_SIGNALS:
    /// @brief A write the window made failed: the mirror has the application's value again.
    void writeFailed(const QString &property, const QString &why);
    /// @brief sondeModel() made a model, to be read now.
    void modelMade();

protected:
    /// @brief A window assigned @p key: written to the application with object_set.
    QVariant updateValue(const QString &key, const QVariant &input) override;

private:
    /// @brief A property as object_inspect describes it.
    struct Property
    {
        QString type; ///< Its type's name.
        QString declaredBy; ///< The class that declares it.
        bool writable = false; ///< Whether object_set can write it.
        bool dynamic = false; ///< Whether it is a dynamic property.
        bool shown = true; ///< Whether the map has it (false: its name is QQmlPropertyMap's).
    };

    QString m_spec; ///< The object's id in the application.
    QString m_origin; ///< See origin().
    QPointer<DaemonClient> m_client; ///< Reads and writes go through it.
    QString m_className; ///< The object's class.
    QList<QPair<QString, Property>> m_properties; ///< Its properties, in object_inspect's order.
    QStringList m_failedWrites; ///< See failedWrites().
    QString m_readOnly; ///< Why a write fails without asking (see setReadOnly()), or empty.
    QList<RemoteModel *> m_models; ///< See models(); children of the mirror.
};

/// @brief The mirrors the viewer's windows use, each read at the fastest rate a window that
///        shows it asks for, and dropped when no window shows it and no ui_open holds it.
class Mirrors : public QObject
{
    Q_OBJECT
public:
    /// @brief Mirrors read and written through @p client.
    explicit Mirrors(DaemonClient *client, QObject *parent = nullptr);

    /// @brief The mirror of @p spec (an object's id in the application, which @p origin
    ///        found), made if needed; @p structure is what object_inspect said, to start it
    ///        with. The caller holds it until it calls release(), so it isn't dropped while
    ///        its window is still being opened.
    Mirror *mirror(const QString &spec, const QString &origin, const QJsonObject &structure);

    /// @brief Window @p window uses @p mirror, wanting it read every @p intervalMs; when the
    ///        window is destroyed, it no longer does.
    void use(Mirror *mirror, QObject *window, int intervalMs);

    /// @brief Lets go of @p mirror, which mirror() gave: dropped if no window uses it.
    void release(Mirror *mirror);

    /// @brief Finds each mirror's object again by the spec that first found it, as after
    ///        the application restarted: its ids are the old process's.
    void findAgain();

    /// @brief Every mirror, for the tests.
    QList<Mirror *> all() const;
    /// @brief Makes every mirror, and those made later, read-only for @p why, or writable
    ///        with an empty @p why (see Mirror::setReadOnly()).
    void setReadOnly(const QString &why);

    /// @brief Says that a window's object can't be read: gone from the application, or not
    ///        found again after a restart. Once per object until it reads again; meanwhile
    ///        it is looked for by the spec that first found it.
    std::function<void(const QString &message)> lost;

private:
    /// @brief What one mirror needs to be read.
    struct Entry
    {
        QPointer<Mirror> mirror; ///< The mirror.
        QHash<QObject *, int> users; ///< The windows that show it, with their rates.
        int holds = 0; ///< mirror() calls not yet released.
        QTimer *timer = nullptr; ///< Reads it.
        bool reading = false; ///< Whether a read is on its way: reads don't pile up.
        bool finding = false; ///< Whether findAgain() is looking for it: no reads till then.
        bool lost = false; ///< Whether lost was called for it since it last read.
        bool readingModels = false; ///< Whether model reads are on their way.
        QString modelError; ///< What lost last said of its models, to say it once.
    };

    /// @brief The key of @p mirror's entry, or -1.
    int keyOf(const Mirror *mirror) const;
    /// @brief Reads the mirror of entry @p key, and its models.
    void read(int key);
    /// @brief Reads the models of entry @p key's mirror with model_read.
    void readModels(int key);
    /// @brief Sets the timer of entry @p key to its fastest user, or drops it with none.
    void reschedule(int key);
    /// @brief Calls lost once for entry @p key, with @p why.
    void reportLost(int key, const QString &why);

    DaemonClient *m_client; ///< Reads go through it.
    QObject *m_root; ///< The mirrors' parent: "sondeMirrors", below the application.
    QHash<int, Entry> m_entries; ///< By a key of their own: an object's id may change.
    int m_nextKey = 0; ///< The last key given.
    QString m_readOnly; ///< See setReadOnly().
};

} // namespace Sonde::Viewer
