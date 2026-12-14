#pragma once
/// @file uritemplate_p.h
/// @brief UriTemplate: the part of RFC 6570 a resource template may use, matched against a
///        URI (design 0111).

#include <QtCore/QHash>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>

#include <optional>

namespace Sonde::Detail {

/// @brief A URI template with `{name}` and `{+name}` variables only (design 0111, D1).
///
/// `{name}` matches one or more characters up to the next `/`, `?` or `#`; `{+name}` one or
/// more of any. A template has at least one variable, at most one `{+name}`, literal text
/// between two variables, and each name once. Values are percent-decoded.
class UriTemplate
{
public:
    /// @brief Parses @p uriTemplate. @return The template, or why it can't be one in
    ///        @p problem.
    static std::optional<UriTemplate> parse(const QString &uriTemplate, QString *problem);

    /// @brief The decoded values of @p uri's variables, by name, if @p uri matches.
    std::optional<QHash<QString, QString>> match(const QString &uri) const;

private:
    UriTemplate() = default;

    QRegularExpression m_pattern; ///< The whole template, anchored, one group per variable.
    QStringList m_names; ///< The variables' names, in the groups' order.
};

} // namespace Sonde::Detail
