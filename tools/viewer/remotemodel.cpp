/// @file remotemodel.cpp
/// @brief RemoteModel: an application's item model, as model_read reads it (design 0071).

#include "remotemodel.h"

#include <array>
#include <utility>

namespace Sonde::Viewer {

namespace {

/// @brief model_read's names of Qt's own roles, with their numbers.
constexpr std::array<std::pair<const char *, int>, 12> kQtRoles{ {
        { "display", Qt::DisplayRole },
        { "decoration", Qt::DecorationRole },
        { "edit", Qt::EditRole },
        { "toolTip", Qt::ToolTipRole },
        { "statusTip", Qt::StatusTipRole },
        { "whatsThis", Qt::WhatsThisRole },
        { "font", Qt::FontRole },
        { "textAlignment", Qt::TextAlignmentRole },
        { "background", Qt::BackgroundRole },
        { "foreground", Qt::ForegroundRole },
        { "checkState", Qt::CheckStateRole },
        { "sizeHint", Qt::SizeHintRole },
} };

/// @brief model_read reads at most this many columns without 'columns'.
constexpr int kMaxColumns = 50;

/// @brief The first and last of the first @p columns cells that differ between @p before and
///        @p after, or {-1, -1}.
std::pair<int, int> changedCells(const QJsonArray &before, const QJsonArray &after, int columns)
{
    int first = -1;
    int last = -1;
    for (int c = 0; c < columns; ++c) {
        if (before.at(c) != after.at(c)) {
            first = first < 0 ? c : first;
            last = c;
        }
    }
    return { first, last };
}

} // namespace

RemoteModel::RemoteModel(QStringList roles, QObject *parent)
    : QAbstractTableModel(parent),
      m_roles(roles.isEmpty() ? QStringList{ QStringLiteral("display") } : std::move(roles))
{
}

QJsonObject RemoteModel::request(const QString &spec) const
{
    return { { QStringLiteral("object"), spec },
             { QStringLiteral("rows"), kMaxRows },
             { QStringLiteral("roles"), QJsonArray::fromStringList(m_roles) } };
}

void RemoteModel::update(const QJsonObject &structure)
{
    QList<QJsonArray> rows;
    for (const auto &r : structure.value(QStringLiteral("rows")).toArray())
        rows << r.toObject().value(QStringLiteral("cells")).toArray();
    const int columns = rows.isEmpty()
            ? std::min(structure.value(QStringLiteral("columnCount")).toInt(), kMaxColumns)
            : static_cast<int>(rows.constFirst().size());
    const QJsonArray headers = structure.value(QStringLiteral("headers")).toArray();

    if (rows.size() != m_rows.size() || columns != m_columns) {
        beginResetModel();
        m_rows = std::move(rows);
        m_columns = columns;
        m_headers = headers;
        endResetModel();
    } else {
        for (int r = 0; r < m_rows.size(); ++r) {
            if (m_rows.at(r) == rows.at(r))
                continue;
            const auto [first, last] = changedCells(m_rows.at(r), rows.at(r), m_columns);
            m_rows.replace(r, rows.at(r));
            if (first >= 0)
                Q_EMIT dataChanged(index(r, first), index(r, last));
        }
        if (headers != m_headers) {
            m_headers = headers;
            if (m_columns > 0)
                Q_EMIT headerDataChanged(Qt::Horizontal, 0, m_columns - 1);
        }
    }
    const int total = structure.value(QStringLiteral("rowCount")).toInt();
    if (total != m_totalRows) {
        m_totalRows = total;
        Q_EMIT totalRowsChanged();
    }
}

int RemoteModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int RemoteModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_columns;
}

QVariant RemoteModel::data(const QModelIndex &index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return { };
    const QJsonArray &cells = m_rows.at(index.row());
    if (index.column() >= cells.size())
        return { };
    const QHash<int, QByteArray> names = roleNames();
    const auto name = names.constFind(role);
    if (name == names.cend())
        return { };
    return cells.at(index.column()).toObject().value(QString::fromUtf8(*name)).toVariant();
}

QVariant RemoteModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole && section >= 0
        && section < m_headers.size()) {
        return m_headers.at(section).toString();
    }
    return QAbstractTableModel::headerData(section, orientation, role);
}

int RemoteModel::roleOf(const QString &name) const
{
    for (const auto &[qtName, role] : kQtRoles) {
        if (name == QLatin1StringView(qtName))
            return role;
    }
    return Qt::UserRole + static_cast<int>(m_roles.indexOf(name));
}

QHash<int, QByteArray> RemoteModel::roleNames() const
{
    QHash<int, QByteArray> names;
    for (const QString &r : m_roles)
        names.insert(roleOf(r), r.toUtf8());
    return names;
}

} // namespace Sonde::Viewer
