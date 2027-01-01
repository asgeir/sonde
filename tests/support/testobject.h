#pragma once

/// @file testobject.h
/// @brief A QObject with properties and methods of many types, used to test
///        introspection and QVariant/JSON conversion.

#include <QtCore/QDebug>
#include <QtCore/QObject>
#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtCore/QSize>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtCore/QVariant>

namespace SondeTest {

/// @brief Opaque value type with no JSON or string conversion.
struct Opaque
{
    int value = 0; ///< Payload.
};

/// @brief A value type with no JSON or string conversion, but a QDebug operator.
struct Printable
{
    int value = 0; ///< Payload.
};

/// @brief Writes @p p as "Printable(value)".
inline QDebug operator<<(QDebug debug, const Printable &p)
{
    const QDebugStateSaver saver(debug);
    debug.nospace() << "Printable(" << p.value << ')';
    return debug;
}

/// @brief A gadget like QGeoCoordinate: two writable properties and a read-only one.
struct Coordinate
{
    Q_GADGET
    Q_PROPERTY(double latitude MEMBER latitude)
    Q_PROPERTY(double longitude MEMBER longitude)
    Q_PROPERTY(bool isValid READ isValid)

public:
    double latitude = 0; ///< Degrees north.
    double longitude = 0; ///< Degrees east.

    /// @brief Whether the coordinate is on the earth (a read-only property).
    bool isValid() const { return latitude >= -90 && latitude <= 90; }

    /// @brief Equal when both properties are (MEMBER properties of a gadget need it).
    friend bool operator==(const Coordinate &a, const Coordinate &b)
    {
        return a.latitude == b.latitude && a.longitude == b.longitude;
    }
    /// @brief Not equal.
    friend bool operator!=(const Coordinate &a, const Coordinate &b) { return !(a == b); }
};

/// @brief A gadget holding another gadget, like QGeoRectangle.
struct Box
{
    Q_GADGET
    Q_PROPERTY(SondeTest::Coordinate corner MEMBER corner)
    Q_PROPERTY(double size MEMBER size)

public:
    Coordinate corner; ///< One corner.
    double size = 0; ///< Length of a side.
};

/// @brief A gadget whose property holds another of its kind, without end.
struct Chain
{
    Q_GADGET
    Q_PROPERTY(QVariant next READ next)

public:
    /// @brief Another chain.
    QVariant next() const { return QVariant::fromValue(Chain{ }); }
};

/// @brief Test object exposing a wide range of property and method types.
class TestObject : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString text MEMBER m_text)
    Q_PROPERTY(bool visible MEMBER m_visible)
    Q_PROPERTY(bool enabled MEMBER m_enabled)
    Q_PROPERTY(int number MEMBER m_number)
    Q_PROPERTY(double real MEMBER m_real)
    Q_PROPERTY(QPoint point MEMBER m_point)
    Q_PROPERTY(QPointF pointF MEMBER m_pointF)
    Q_PROPERTY(QSize size MEMBER m_size)
    Q_PROPERTY(QSizeF sizeF MEMBER m_sizeF)
    Q_PROPERTY(QRect rect MEMBER m_rect)
    Q_PROPERTY(QRectF rectF MEMBER m_rectF)
    Q_PROPERTY(QUrl url MEMBER m_url)
    Q_PROPERTY(QByteArray bytes MEMBER m_bytes)
    Q_PROPERTY(Mode mode MEMBER m_mode)
    Q_PROPERTY(Options options READ options WRITE setOptions)
    Q_PROPERTY(QObject *buddy MEMBER m_buddy)
    Q_PROPERTY(TestObject *peer MEMBER m_peer)
    Q_PROPERTY(QVariant anything MEMBER m_anything)
    Q_PROPERTY(QStringList list MEMBER m_list)
    Q_PROPERTY(int readOnly READ readOnly CONSTANT)
    Q_PROPERTY(int rejecting READ rejecting WRITE setRejecting)

public:
    /// @brief Enumeration exposed to the meta-object system.
    enum Mode { Idle, Busy, Broken };
    Q_ENUM(Mode)

    /// @brief Flag enumeration exposed to the meta-object system.
    enum Option { None = 0, Fast = 1, Safe = 2 };
    Q_DECLARE_FLAGS(Options, Option)
    Q_FLAG(Options)

    /// @brief Creates the object with an optional parent and objectName.
    explicit TestObject(QObject *parent = nullptr, const QString &name = { }) : QObject(parent)
    {
        setObjectName(name);
    }

    /// @brief Getter for the flags property.
    Options options() const { return m_options; }
    /// @brief Setter for the flags property.
    void setOptions(Options o) { m_options = o; }

    /// @brief A constant property.
    int readOnly() const { return 42; }
    /// @brief Getter of a property whose setter is a no-op.
    int rejecting() const { return 0; }
    /// @brief Setter that ignores its argument.
    void setRejecting(int /*unused*/) { }

    /// @brief Invokable that adds two numbers.
    Q_INVOKABLE int add(int a, int b) { return a + b; }
    /// @brief Invokable that takes @p ms milliseconds, for object_invoke's timed (design 0178).
    Q_INVOKABLE int sleepFor(int ms)
    {
        QThread::msleep(static_cast<unsigned long>(ms));
        return ms;
    }
    /// @brief Invokable overloaded on argument type.
    Q_INVOKABLE QString describe(const QString &s) { return QStringLiteral("string:") + s; }
    /// @brief Invokable with an argument that JSON cannot express.
    Q_INVOKABLE void takeOpaque(SondeTest::Opaque /*unused*/) { }
    /// @brief Invokable that returns a point.
    Q_INVOKABLE QPoint origin() const { return { 1, 2 }; }
    /// @brief Invokable taking a gadget: the sum of its latitude and longitude.
    Q_INVOKABLE double sum(const SondeTest::Coordinate &c) const
    {
        return c.latitude + c.longitude;
    }
    /// @brief Invokable returning a list of maps that hold gadgets, as the viewer's model data does.
    Q_INVOKABLE QVariantList places() const
    {
        return { QVariantMap{
                { QStringLiteral("name"), QStringLiteral("a") },
                { QStringLiteral("at"), QVariant::fromValue(Coordinate{ 64, -22 }) } } };
    }

    /// @brief Invokable returning 0 to @p count - 1, counting its calls (design 0195).
    Q_INVOKABLE QVariantList numbers(int count)
    {
        ++numbersCalls;
        QVariantList list;
        list.reserve(count);
        for (int i = 0; i < count; ++i)
            list << i;
        return list;
    }

    /// @brief Invokable returning @p count new children, which the caller deletes (design
    ///        0195).
    Q_INVOKABLE QVariantList makeChildren(int count)
    {
        QVariantList list;
        list.reserve(count);
        for (int i = 0; i < count; ++i)
            list << QVariant::fromValue(new QObject(this));
        return list;
    }

    /// @brief Invokable returning @p value as a variant, as inputMethodQuery() does.
    Q_INVOKABLE QVariant echo(const QString &value) const { return value; }

    /// @brief Invokable taking any value: its type and text, e.g. "QString:a".
    Q_INVOKABLE QString typed(const QVariant &value) const
    {
        return QString::fromLatin1(value.typeName()) + QLatin1Char(':') + value.toString();
    }

public Q_SLOTS:
    /// @brief Slot with no arguments that counts calls.
    void poke()
    {
        ++pokes;
        Q_EMIT poked();
    }
    /// @brief Slot taking an enum.
    void setMode(SondeTest::TestObject::Mode mode) { m_mode = mode; }

Q_SIGNALS:
    /// @brief Emitted by poke().
    void poked();
    /// @brief Emitted by tests, with two arguments.
    void pinged(int count, const QString &note);
    /// @brief Overload of pinged() without arguments.
    void pinged();
    /// @brief Emitted by tests, with an argument JSON can't express.
    void sentOpaque(SondeTest::Opaque value);
    /// @brief Emitted by tests; the default argument makes moc add a clone, nudged().
    void nudged(int amount = 1);

public:
    int pokes = 0; ///< Number of poke() calls.
    int numbersCalls = 0; ///< Number of numbers() calls.
    QString m_text; ///< Backing field.
    bool m_visible = true; ///< Backing field.
    bool m_enabled = true; ///< Backing field.
    int m_number = 0; ///< Backing field.
    double m_real = 0; ///< Backing field.
    QPoint m_point; ///< Backing field.
    QPointF m_pointF; ///< Backing field.
    QSize m_size; ///< Backing field.
    QSizeF m_sizeF; ///< Backing field.
    QRect m_rect; ///< Backing field.
    QRectF m_rectF; ///< Backing field.
    QUrl m_url; ///< Backing field.
    QByteArray m_bytes; ///< Backing field.
    Mode m_mode = Idle; ///< Backing field.
    Options m_options; ///< Backing field.
    QObject *m_buddy = nullptr; ///< Backing field.
    TestObject *m_peer = nullptr; ///< Backing field.
    QVariant m_anything; ///< Backing field.
    QStringList m_list; ///< Backing field.
};

/// @brief Something that moves: a position with a change signal.
class Mover : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int x READ x WRITE setX NOTIFY xChanged)
public:
    using QObject::QObject;
    /// @brief The position.
    int x() const { return m_x; }
    /// @brief Moves it to @p x.
    void setX(int x)
    {
        if (x != m_x) {
            m_x = x;
            emit xChanged();
        }
    }
signals:
    /// @brief x changed.
    void xChanged();

private:
    int m_x = 0; ///< The position.
};

/// @brief Holds one Mover at a time, with a change signal: a path's middle step.
class MoverHolder : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject *mover READ mover WRITE setMover NOTIFY moverChanged)
public:
    using QObject::QObject;
    /// @brief The mover held.
    QObject *mover() const { return m_mover; }
    /// @brief Holds @p mover instead.
    void setMover(QObject *mover)
    {
        if (mover != m_mover) {
            m_mover = mover;
            emit moverChanged();
        }
    }
signals:
    /// @brief mover changed.
    void moverChanged();

private:
    QObject *m_mover = nullptr; ///< The mover held.
};

} // namespace SondeTest

Q_DECLARE_METATYPE(SondeTest::Opaque)
Q_DECLARE_METATYPE(SondeTest::Printable)
Q_DECLARE_OPERATORS_FOR_FLAGS(SondeTest::TestObject::Options)
