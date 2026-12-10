#pragma once

/// @file valuebudget_p.h
/// @brief Private: the size budget of the values in one reply (design 0092).

#include <sonde/global.h>

#include <QtCore/QJsonValue>
#include <QtCore/QString>
#include <QtCore/QVariant>

namespace Sonde::ObjectTree {

/// @brief How much of a reply's values variantToJson() may still convert.
/// @details A string longer than kMaxChars is cut, a list or map keeps its first
///          kMaxElements, and once the reply has kMaxReply characters of values, later
///          values aren't converted at all. One budget is shared by every value of a reply.
class ValueBudget
{
public:
    /// @brief The characters of one string, or one byte array's text.
    static constexpr qsizetype kMaxChars = 2000;
    /// @brief The elements of one list or map.
    static constexpr qsizetype kMaxElements = 200;
    /// @brief The characters of every value in one reply.
    static constexpr qsizetype kMaxReply = qsizetype{ 1024 } * 1024;

    /// @brief Whether a value was cut, or left out, so the reply should say how to read it.
    bool wasCut() const { return m_cut; }
    /// @brief Whether the reply is full: further values are left out.
    bool full() const { return m_left <= 0; }
    /// @brief Counts @p chars against the reply.
    void spend(qsizetype chars) { m_left -= chars; }
    /// @brief Notes that a value was cut or left out.
    void markCut() { m_cut = true; }

private:
    qsizetype m_left = kMaxReply; ///< Characters the reply may still have.
    bool m_cut = false; ///< Whether a value was cut or left out.
};

/// @brief variantToJson() within @p budget: as the public one, but a long string, a long
///        list or map, and every value after the reply is full, are cut (design 0092).
SONDE_CORE_EXPORT QJsonValue variantToJson(const QVariant &value, ValueBudget &budget);

/// @brief What a value the reply had no room for reads as.
SONDE_CORE_EXPORT QString notReadValue();

} // namespace Sonde::ObjectTree
