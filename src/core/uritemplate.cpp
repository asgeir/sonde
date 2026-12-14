/// @file uritemplate.cpp
/// @brief UriTemplate: parsing a resource template and matching a URI against it (design
///        0111).

#include "uritemplate_p.h"

#include <QtCore/QUrl>

#include <algorithm>
#include <utility>

namespace Sonde::Detail {

namespace {

/// @brief Whether @p c may be in a variable's name: RFC 6570's varchar without
///        percent-encoding (letters, digits, '_' and '.').
bool isNameCharacter(QChar c)
{
    return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
            || c == u'_' || c == u'.';
}

/// @brief A variable's name from its expression @p expression (between the braces), and
///        whether it is `{+name}`; or why it can't be one, in @p problem.
std::optional<std::pair<QString, bool>> variableIn(const QString &expression, QString *problem)
{
    const bool reserved = expression.startsWith(u'+');
    const QString name = reserved ? expression.mid(1) : expression;
    if (name.isEmpty()) {
        *problem = QStringLiteral("a variable with no name");
        return std::nullopt;
    }
    if (!std::all_of(name.cbegin(), name.cend(), isNameCharacter)) {
        *problem = QStringLiteral("{%1}: only {name} and {+name} are supported, with names "
                                  "of letters, digits, '_' and '.'")
                           .arg(expression);
        return std::nullopt;
    }
    return std::pair{ name, reserved };
}

/// @brief Why a variable @p name can't follow the ones in @p names, or an empty string:
///        @p secondReserved for a second `{+name}`, @p afterVariable for one with no text
///        before it since the last variable.
QString clashOf(const QStringList &names, const QString &name, bool secondReserved,
                bool afterVariable)
{
    if (afterVariable)
        return QStringLiteral("two variables with nothing between them: put text between");
    if (names.contains(name))
        return QStringLiteral("the variable %1 is used twice").arg(name);
    if (secondReserved)
        return QStringLiteral("more than one {+name} variable");
    return { };
}

} // namespace

std::optional<UriTemplate> UriTemplate::parse(const QString &uriTemplate, QString *problem)
{
    QString why;
    UriTemplate t;
    QString pattern = QStringLiteral("^");
    bool hasReserved = false;
    bool afterVariable = false; // the last part was a variable: the next needs a literal
    qsizetype i = 0;
    while (why.isEmpty() && i < uriTemplate.size()) {
        const qsizetype open = uriTemplate.indexOf(u'{', i);
        const qsizetype end = open < 0 ? uriTemplate.size() : open;
        const QString literal = uriTemplate.mid(i, end - i);
        if (literal.contains(u'}')) {
            why = QStringLiteral("a '}' with no '{' before it");
            break;
        }
        if (!literal.isEmpty()) {
            pattern += QRegularExpression::escape(literal);
            afterVariable = false;
        }
        if (open < 0)
            break;
        const qsizetype close = uriTemplate.indexOf(u'}', open);
        if (close < 0) {
            why = QStringLiteral("a '{' with no '}' after it");
            break;
        }
        const auto variable = variableIn(uriTemplate.mid(open + 1, close - open - 1), &why);
        if (!variable)
            break;
        const auto &[name, reserved] = *variable;
        why = clashOf(t.m_names, name, reserved && hasReserved, afterVariable);
        hasReserved = hasReserved || reserved;
        t.m_names << name;
        pattern += reserved ? QStringLiteral("(.+)") : QStringLiteral("([^/?#]+)");
        afterVariable = true;
        i = close + 1;
    }
    if (why.isEmpty() && t.m_names.isEmpty())
        why = QStringLiteral("no variables: use addResource() for a fixed URI");
    if (!why.isEmpty()) {
        if (problem)
            *problem = std::move(why);
        return std::nullopt;
    }
    t.m_pattern.setPattern(pattern + u'$');
    t.m_pattern.setPatternOptions(QRegularExpression::DotMatchesEverythingOption);
    return t;
}

std::optional<QHash<QString, QString>> UriTemplate::match(const QString &uri) const
{
    const QRegularExpressionMatch m = m_pattern.match(uri);
    if (!m.hasMatch())
        return std::nullopt;
    QHash<QString, QString> values;
    for (qsizetype i = 0; i < m_names.size(); ++i) {
        values.insert(m_names.at(i),
                      QUrl::fromPercentEncoding(m.captured(static_cast<int>(i) + 1).toUtf8()));
    }
    return values;
}

} // namespace Sonde::Detail
