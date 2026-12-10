#pragma once

/// @file remotemodel.h
/// @brief RemoteModel: the viewer's copy of an item model of the application, which its
///        windows show as they would the model itself (design 0071, phase 2).

#include <QtCore/QAbstractTableModel>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QStringList>

namespace Sonde::Viewer {

/// @brief A table of an application's model, as model_read gives it: its first rows and
///        columns, with the roles a window asked for.
///
/// The mirror of a model, or of a view that shows one, makes it when a window calls
/// `sonde.model()` (Mirror::sondeModel()); Mirrors reads it with model_read at the mirror's
/// rate. Only the top level of a tree: model_read reads one level at a time.
class RemoteModel : public QAbstractTableModel
{
    Q_OBJECT
    /// @brief The application's row count, which may be more than rowCount() shows.
    Q_PROPERTY(int totalRows READ totalRows NOTIFY totalRowsChanged)
public:
    /// @brief At most this many rows are read: model_read's most for one call.
    static constexpr int kMaxRows = 500;

    /// @brief A model whose cells have the roles @p roles (model_read's names), or "display"
    ///        alone if it is empty.
    explicit RemoteModel(QStringList roles, QObject *parent = nullptr);

    /// @brief The roles, as model_read names them.
    QStringList roles() const { return m_roles; }
    /// @brief model_read's arguments for the model of @p spec (the object's id).
    QJsonObject request(const QString &spec) const;
    /// @brief Takes model_read's structured content @p structure as the model's state.
    ///        Rows and columns that come or go reset the model; changed cells and headers are
    ///        signalled as such.
    void update(const QJsonObject &structure);
    /// @brief See the totalRows property.
    int totalRows() const { return m_totalRows; }

    /// @brief The rows read.
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    /// @brief The columns read.
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    /// @brief A cell's value for @p role, as model_read gave it.
    QVariant data(const QModelIndex &index, int role) const override;
    /// @brief The application's header labels; numbers where it has none.
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    /// @brief The roles, by the names model_read gave them, so QML reads `model.toolTip`.
    QHash<int, QByteArray> roleNames() const override;

Q_SIGNALS:
    /// @brief The application's row count changed.
    void totalRowsChanged();

private:
    /// @brief The role number of model_read's role name @p name.
    int roleOf(const QString &name) const;

    QStringList m_roles; ///< See roles().
    QList<QJsonArray> m_rows; ///< Each row's cells: {role name: value}.
    int m_columns = 0; ///< The columns read.
    QJsonArray m_headers; ///< Header labels, or empty.
    int m_totalRows = 0; ///< See totalRows().
};

} // namespace Sonde::Viewer
