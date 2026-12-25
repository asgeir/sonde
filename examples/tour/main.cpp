/// @file main.cpp
/// @brief The tour's application (design 0064): one window with something for each of
///        Sonde's tools, which an agent shows its user by following TOUR.md.
///
/// A table of items with a filter, buttons, menus and shortcuts; a details panel whose tags
/// stick out when the window is narrow; a Qt Quick panel with a binding that breaks; a worker
/// thread that processes items; and "Process all", which blocks the main thread for a
/// moment. The Tour menu's "Freeze for 10 seconds" blocks it for longer, and its "Plant the
/// bug" switches on the last chapter's bug.

#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/qmltools.h>
#include <sonde/quickintegration.h>
#include <sonde/server.h>
#include <sonde/widgetsintegration.h>

#include <QtCore/QAbstractTableModel>
#include <QtCore/QElapsedTimer>
#include <QtCore/QList>
#include <QtCore/QLoggingCategory>
#include <QtCore/QSortFilterProxyModel>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtQuickWidgets/QQuickWidget>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTableView>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <iterator>
#include <numeric>

Q_LOGGING_CATEGORY(lcItems, "tour.items")
Q_LOGGING_CATEGORY(lcWork, "tour.work")

/// @brief Blocks the main thread for @p ms, as a hang would. Never inlined, so the stalls
///        event's stack samples name it.
Q_NEVER_INLINE void freezeOnPurpose(int ms);

void freezeOnPurpose(int ms)
{
    QThread::msleep(static_cast<unsigned long>(ms));
    qCInfo(lcWork) << "The freeze is over";
}

/// @brief Prepares @p names for processing: slow on purpose, on the main thread, so the
///        window freezes for about @p ms and the stalls event's stack samples show this
///        function. Never inlined, so it has a frame of its own.
Q_NEVER_INLINE void prepareBatch(const QStringList &names, int ms);

void prepareBatch(const QStringList &names, int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        // Busy, as real preparation would be: sorting and normalising, again and again.
        QStringList copy = names;
        for (QString &name : copy)
            name = name.trimmed().toLower();
        copy.sort();
    }
}

namespace {

/// @brief One item in the table.
struct Item
{
    QString name; ///< Its name.
    int quantity = 0; ///< How many.
    QString state; ///< "new", "queued" or "done".
};

/// @brief The items: name, quantity and state, one row each.
class ItemsModel : public QAbstractTableModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int done READ done NOTIFY statesChanged)

public:
    /// @brief The columns.
    enum Column { Name, Quantity, State, ColumnCount };

    using QAbstractTableModel::QAbstractTableModel;

    /// @brief One row per item.
    int rowCount(const QModelIndex &parent = { }) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(m_items.size());
    }
    /// @brief Name, Quantity and State.
    int columnCount(const QModelIndex &parent = { }) const override
    {
        return parent.isValid() ? 0 : ColumnCount;
    }
    /// @brief A cell's text.
    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::EditRole))
            return { };
        const Item &item = m_items.at(index.row());
        switch (index.column()) {
        case Name:
            return item.name;
        case Quantity:
            return item.quantity;
        default:
            return item.state;
        }
    }
    /// @brief The columns' names.
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return { };
        static const std::array<QString, ColumnCount> names{ QStringLiteral("Name"),
                                                             QStringLiteral("Quantity"),
                                                             QStringLiteral("State") };
        return names.at(static_cast<std::size_t>(section));
    }

    /// @brief How many items there are.
    int count() const { return rowCount(); }
    /// @brief The item in @p row.
    const Item &at(int row) const { return m_items.at(row); }
    /// @brief How many items are done.
    int done() const
    {
        return static_cast<int>(std::count_if(m_items.cbegin(), m_items.cend(), [](const Item &i) {
            return i.state == QLatin1String("done");
        }));
    }

    /// @brief The quantities of every item, added up.
    int total() const
    {
        return std::accumulate(m_items.cbegin(), m_items.cend(), 0,
                               [](int sum, const Item &i) { return sum + i.quantity; });
    }

    /// @brief Adds an item, at the end.
    void addItem(const QString &name, int quantity)
    {
        const int row = rowCount();
        beginInsertRows({ }, row, row);
        m_items.append({ name, quantity, QStringLiteral("new") });
        endInsertRows();
        Q_EMIT itemAdded(name, quantity);
        Q_EMIT countChanged(count());
    }
    /// @brief Removes the item in @p row.
    void removeItem(int row)
    {
        const QString name = m_items.at(row).name;
        beginRemoveRows({ }, row, row);
        m_items.removeAt(row);
        endRemoveRows();
        Q_EMIT itemRemoved(name);
        Q_EMIT countChanged(count());
        Q_EMIT statesChanged();
    }
    /// @brief Sets the state of the item called @p name.
    void setState(const QString &name, const QString &state)
    {
        for (auto it = m_items.begin(); it != m_items.end(); ++it) {
            if (it->name == name) {
                it->state = state;
                const auto row = static_cast<int>(std::distance(m_items.begin(), it));
                const QModelIndex cell = index(row, State);
                Q_EMIT dataChanged(cell, cell);
            }
        }
        Q_EMIT statesChanged();
    }

Q_SIGNALS:
    /// @brief An item was added.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names them _t1, _t2
    void itemAdded(const QString &name, int quantity);
    /// @brief An item was removed.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names it _t1
    void itemRemoved(const QString &name);
    /// @brief The number of items changed.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names it _t1
    void countChanged(int count);
    /// @brief An item's state changed, or a done one was removed.
    void statesChanged();

private:
    QList<Item> m_items; ///< The items, in order.
};

/// @brief Processes items, one every 300 ms, on a worker thread with an event loop.
class Processor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int queued READ queued NOTIFY changed)
    Q_PROPERTY(int processed READ processed NOTIFY changed)

public:
    /// @brief Named "processor"; takes an item every @p paceMs milliseconds.
    explicit Processor(int paceMs)
    {
        setObjectName(QStringLiteral("processor"));
        m_timer.setInterval(paceMs);
        connect(&m_timer, &QTimer::timeout, this, &Processor::processOne);
    }

    /// @brief Items waiting.
    int queued() const { return static_cast<int>(m_queue.size()); }
    /// @brief Items done since the start.
    int processed() const { return m_processed; }

public Q_SLOTS:
    /// @brief Queues @p names; on this object's thread.
    void enqueue(const QStringList &names)
    {
        m_queue += names;
        Q_EMIT changed();
        if (!m_timer.isActive())
            m_timer.start();
    }

Q_SIGNALS:
    /// @brief The item called @p name was processed.
    // NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): moc names it _t1
    void itemProcessed(const QString &name);
    /// @brief queued or processed changed.
    void changed();

private:
    /// @brief Processes the first item waiting.
    void processOne()
    {
        if (m_queue.isEmpty()) {
            m_timer.stop();
            return;
        }
        const QString name = m_queue.takeFirst();
        ++m_processed;
        qCInfo(lcWork) << "Processed" << name;
        Q_EMIT itemProcessed(name);
        Q_EMIT changed();
    }

    QStringList m_queue; ///< Waiting.
    int m_processed = 0; ///< Done.
    QTimer m_timer{ this }; ///< Paces the work; a child, so moveToThread() takes it along.
};

/// @brief The tour's window.
class TourWindow : public QMainWindow
{
    Q_OBJECT

public:
    /// @brief The window, over @p items and @p filter, sending work to @p processor.
    ///        "Freeze" in the Tour menu lasts @p freezeMs.
    TourWindow(ItemsModel *items, QSortFilterProxyModel *filter, Processor *processor, int freezeMs)
        : m_items(items), m_filter(filter), m_processor(processor), m_freezeMs(freezeMs)
    {
        setObjectName(QStringLiteral("tourWindow"));
        setWindowTitle(QStringLiteral("Sonde tour"));
        buildActions();

        auto *central = new QWidget;
        auto *columns = new QHBoxLayout(central);
        columns->addLayout(buildItemsColumn(), 3);
        columns->addLayout(buildSideColumn(), 2);
        setCentralWidget(central);
        statusBar()->showMessage(QStringLiteral("Ready"));
        resize(900, 560);
        updateDetails();
        connect(m_items, &ItemsModel::countChanged, this, &TourWindow::closeOldSummary);
    }

private:
    /// @brief The menus, the toolbar, and their shortcuts.
    void buildActions()
    {
        auto *add = new QAction(QStringLiteral("&Add item"), this);
        add->setObjectName(QStringLiteral("addAction"));
        add->setShortcut(QKeySequence(QStringLiteral("Ctrl+N")));
        connect(add, &QAction::triggered, this, &TourWindow::addItem);
        auto *remove = new QAction(QStringLiteral("&Remove item"), this);
        remove->setObjectName(QStringLiteral("removeAction"));
        remove->setShortcut(QKeySequence::Delete);
        connect(remove, &QAction::triggered, this, &TourWindow::removeItem);
        auto *process = new QAction(QStringLiteral("&Process all"), this);
        process->setObjectName(QStringLiteral("processAction"));
        process->setShortcut(QKeySequence(QStringLiteral("Ctrl+P")));
        connect(process, &QAction::triggered, this, &TourWindow::processAll);
        auto *summary = new QAction(QStringLiteral("&Summary"), this);
        summary->setObjectName(QStringLiteral("summaryAction"));
        summary->setShortcut(QKeySequence(QStringLiteral("Ctrl+I")));
        connect(summary, &QAction::triggered, this, &TourWindow::showSummary);
        auto *freeze = new QAction(QStringLiteral("&Freeze for 10 seconds"), this);
        freeze->setObjectName(QStringLiteral("freezeAction"));
        connect(freeze, &QAction::triggered, this, &TourWindow::freeze);
        auto *plant = new QAction(QStringLiteral("Plant the &bug"), this);
        plant->setObjectName(QStringLiteral("plantBugAction"));
        plant->setStatusTip(QStringLiteral("For the tour's last chapter: something stops "
                                           "working as it should"));
        plant->setCheckable(true);
        connect(plant, &QAction::toggled, this, [this](bool on) {
            m_bugPlanted = on;
            qCInfo(lcItems) << (on ? "The tour's bug is planted" : "The tour's bug is gone");
        });

        QMenu *items = menuBar()->addMenu(QStringLiteral("&Items"));
        items->addAction(add);
        items->addAction(remove);
        items->addSeparator();
        items->addAction(process);
        items->addAction(summary);
        QMenu *tour = menuBar()->addMenu(QStringLiteral("&Tour"));
        tour->addAction(freeze);
        tour->addAction(plant);

        QToolBar *bar = addToolBar(QStringLiteral("Items"));
        bar->setObjectName(QStringLiteral("itemsToolBar"));
        bar->addAction(add);
        bar->addAction(remove);
        bar->addAction(process);
    }

    /// @brief The filter, the table, and the row to add an item.
    QVBoxLayout *buildItemsColumn()
    {
        auto *column = new QVBoxLayout;
        auto *filterEdit = new QLineEdit;
        filterEdit->setObjectName(QStringLiteral("filterEdit"));
        filterEdit->setPlaceholderText(QStringLiteral("Filter by name"));
        filterEdit->setClearButtonEnabled(true);
        connect(filterEdit, &QLineEdit::textChanged, m_filter,
                &QSortFilterProxyModel::setFilterFixedString);
        column->addWidget(filterEdit);

        m_table = new QTableView;
        m_table->setObjectName(QStringLiteral("itemsTable"));
        m_table->setModel(m_filter);
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_table->setSelectionMode(QAbstractItemView::SingleSelection);
        m_table->horizontalHeader()->setStretchLastSection(true);
        m_table->verticalHeader()->hide();
        connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
                &TourWindow::updateDetails);
        // The selected item's state changes too, as the worker gets to it.
        connect(m_filter, &QAbstractItemModel::dataChanged, this, &TourWindow::updateDetails);
        column->addWidget(m_table, 1);

        auto *addRow = new QHBoxLayout;
        m_nameEdit = new QLineEdit;
        m_nameEdit->setObjectName(QStringLiteral("nameEdit"));
        m_nameEdit->setPlaceholderText(QStringLiteral("New item's name"));
        connect(m_nameEdit, &QLineEdit::returnPressed, this, &TourWindow::addItem);
        m_quantity = new QSpinBox;
        m_quantity->setObjectName(QStringLiteral("quantitySpin"));
        m_quantity->setRange(1, 999);
        m_quantity->setValue(1);
        auto *addButton = new QPushButton(QStringLiteral("Add"));
        addButton->setObjectName(QStringLiteral("addButton"));
        addButton->setToolTip(QStringLiteral("Add an item with this name (Ctrl+N)"));
        connect(addButton, &QPushButton::clicked, this, &TourWindow::addItem);
        auto *removeButton = new QPushButton(QStringLiteral("Remove"));
        removeButton->setObjectName(QStringLiteral("removeButton"));
        removeButton->setToolTip(QStringLiteral("Remove the selected item (Delete)"));
        connect(removeButton, &QPushButton::clicked, this, &TourWindow::removeItem);
        auto *processButton = new QPushButton(QStringLiteral("Process all"));
        processButton->setObjectName(QStringLiteral("processButton"));
        processButton->setToolTip(QStringLiteral("Send every new item to the worker (Ctrl+P)"));
        connect(processButton, &QPushButton::clicked, this, &TourWindow::processAll);
        // A click leaves the focus where it was. A user who types to their agent without
        // clicking the terminal first would press a button that has it with every space.
        for (QPushButton *button : { addButton, removeButton, processButton })
            button->setFocusPolicy(Qt::TabFocus);
        addRow->addWidget(m_nameEdit, 1);
        addRow->addWidget(m_quantity);
        addRow->addWidget(addButton);
        addRow->addWidget(removeButton);
        addRow->addWidget(processButton);
        column->addLayout(addRow);
        return column;
    }

    /// @brief The selected item's details, its tags, and the Qt Quick panel.
    QVBoxLayout *buildSideColumn()
    {
        auto *column = new QVBoxLayout;
        auto *details = new QGroupBox(QStringLiteral("Selected item"));
        details->setObjectName(QStringLiteral("detailsPanel"));
        auto *form = new QFormLayout(details);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow); // as on Linux, on macOS too
        m_selectedName = new QLabel;
        m_selectedName->setObjectName(QStringLiteral("selectedName"));
        m_selectedQuantity = new QLabel;
        m_selectedQuantity->setObjectName(QStringLiteral("selectedQuantity"));
        m_selectedState = new QLabel;
        m_selectedState->setObjectName(QStringLiteral("selectedState"));
        form->addRow(QStringLiteral("Name:"), m_selectedName);
        form->addRow(QStringLiteral("Quantity:"), m_selectedQuantity);
        form->addRow(QStringLiteral("State:"), m_selectedState);

        // Tags placed by hand at fixed positions, with no layout: when the window is narrow,
        // the row is narrower than they are, and the last one is cut off.
        auto *tags = new QWidget;
        tags->setObjectName(QStringLiteral("tagsRow"));
        tags->setMinimumHeight(26);
        const std::array<QString, 3> names{ QStringLiteral("fresh"), QStringLiteral("organic"),
                                            QStringLiteral("on sale") };
        int x = 0;
        for (const QString &name : names) {
            auto *tag = new QLabel(name, tags);
            tag->setObjectName(QStringLiteral("tag-") + QString(name).replace(u' ', u'-'));
            tag->setAlignment(Qt::AlignCenter);
            tag->setFrameShape(QFrame::StyledPanel);
            tag->setGeometry(x, 0, 64, 24);
            x += 70;
        }
        form->addRow(QStringLiteral("Tags:"), tags);
        column->addWidget(details);

        auto *quick = new QQuickWidget;
        quick->setObjectName(QStringLiteral("levelView"));
        quick->setResizeMode(QQuickWidget::SizeRootObjectToView);
        quick->setSource(QUrl(QStringLiteral("qrc:/qt/qml/SondeTour/Panel.qml")));
        quick->setMinimumHeight(150);
        column->addWidget(quick);
        column->addStretch(1);
        return column;
    }

    /// @brief Adds an item from the name field and the quantity.
    void addItem()
    {
        const QString name = m_nameEdit->text().trimmed();
        if (name.isEmpty()) {
            qCWarning(lcItems) << "Not added: an item needs a name";
            statusBar()->showMessage(QStringLiteral("Type a name first"), 3000);
            return;
        }
        m_items->addItem(name, m_quantity->value());
        qCInfo(lcItems).noquote() << "Added" << name
                                  << QStringLiteral("(%1)").arg(m_quantity->value());
        statusBar()->showMessage(QStringLiteral("Added %1").arg(name), 3000);
        m_nameEdit->clear();
    }

    /// @brief Removes the selected item.
    void removeItem()
    {
        const QModelIndex current = m_table->currentIndex();
        if (!current.isValid()) {
            statusBar()->showMessage(QStringLiteral("Select an item first"), 3000);
            return;
        }
        // The table shows the filter's rows; the item's row in the model is another number
        // while a filter is set. The planted bug skips that mapping.
        const int row = m_bugPlanted ? current.row() : m_filter->mapToSource(current).row();
        const QString name = m_items->at(row).name;
        m_items->removeItem(row);
        qCInfo(lcItems).noquote() << "Removed" << name;
        statusBar()->showMessage(QStringLiteral("Removed %1").arg(name), 3000);
        updateDetails();
    }

    /// @brief Prepares every new item, which freezes the window for a moment, then sends
    ///        them to the worker.
    void processAll()
    {
        QStringList names;
        for (int row = 0; row < m_items->count(); ++row) {
            if (m_items->at(row).state == QLatin1String("new"))
                names << m_items->at(row).name;
        }
        if (names.isEmpty()) {
            statusBar()->showMessage(QStringLiteral("Nothing new to process"), 3000);
            return;
        }
        prepareBatch(names, 1200);
        for (const QString &name : std::as_const(names))
            m_items->setState(name, QStringLiteral("queued"));
        qCInfo(lcWork) << "Sent" << names.size() << "item(s) to the worker";
        QMetaObject::invokeMethod(m_processor, "enqueue", Qt::QueuedConnection,
                                  Q_ARG(QStringList, names));
    }

    /// @brief Freezes the window, once it has closed the menu and shown that it is about to:
    ///        a frozen window looks like any other.
    void freeze()
    {
        statusBar()->showMessage(QStringLiteral("Frozen on purpose: click some rows"));
        QTimer::singleShot(300, this, [this] {
            freezeOnPurpose(m_freezeMs);
            statusBar()->showMessage(QStringLiteral("No longer frozen"), 5000);
        });
    }

    /// @brief Shows how many items there are, in a dialog beside the window's work.
    void showSummary()
    {
        if (!m_summary) {
            m_summary = new QDialog(this);
            m_summary->setObjectName(QStringLiteral("summaryDialog"));
            m_summary->setWindowTitle(QStringLiteral("Summary"));
            // The tour's user is typing to their agent: leave the keyboard there.
            m_summary->setAttribute(Qt::WA_ShowWithoutActivating);
            m_summaryText = new QLabel;
            m_summaryText->setObjectName(QStringLiteral("summaryText"));
            auto *layout = new QVBoxLayout(m_summary);
            layout->setContentsMargins(24, 24, 24, 24);
            layout->addWidget(m_summaryText);
        }
        m_summaryText->setText(QStringLiteral("%1 items, %2 pieces in all")
                                       .arg(m_items->count())
                                       .arg(m_items->total()));
        m_summary->show();
    }

    /// @brief Closes the summary once an item is added or removed: what it says is no longer
    ///        so. The user sees only that it went, which chapter 6 explains.
    void closeOldSummary()
    {
        if (m_summary)
            m_summary->close();
    }

    /// @brief Shows the selected item in the details panel.
    void updateDetails()
    {
        const QModelIndex current = m_table->currentIndex();
        if (!current.isValid()) {
            m_selectedName->setText(QStringLiteral("(none)"));
            m_selectedQuantity->clear();
            m_selectedState->clear();
            return;
        }
        const Item &item = m_items->at(m_filter->mapToSource(current).row());
        m_selectedName->setText(item.name);
        m_selectedQuantity->setText(QString::number(item.quantity));
        m_selectedState->setText(item.state);
    }

    ItemsModel *m_items; ///< The items.
    QSortFilterProxyModel *m_filter; ///< What the table shows.
    Processor *m_processor; ///< On the worker thread.
    int m_freezeMs; ///< How long "Freeze" lasts.
    QTableView *m_table = nullptr; ///< The items.
    QLineEdit *m_nameEdit = nullptr; ///< The new item's name.
    QSpinBox *m_quantity = nullptr; ///< The new item's quantity.
    QLabel *m_selectedName = nullptr; ///< In the details panel.
    QLabel *m_selectedQuantity = nullptr; ///< In the details panel.
    QLabel *m_selectedState = nullptr; ///< In the details panel.
    QDialog *m_summary = nullptr; ///< The Items menu's "Summary", once it was opened.
    QLabel *m_summaryText = nullptr; ///< In the summary.
    bool m_bugPlanted = false; ///< The Tour menu's "Plant the bug".
};

/// @brief The items the tour starts with: enough that the table scrolls.
void addStartingItems(ItemsModel *items)
{
    const QStringList names{
        QStringLiteral("Apple"),      QStringLiteral("Apricot"),   QStringLiteral("Banana"),
        QStringLiteral("Blackberry"), QStringLiteral("Blueberry"), QStringLiteral("Cherry"),
        QStringLiteral("Clementine"), QStringLiteral("Coconut"),   QStringLiteral("Date"),
        QStringLiteral("Fig"),        QStringLiteral("Grape"),     QStringLiteral("Grapefruit"),
        QStringLiteral("Guava"),      QStringLiteral("Kiwi"),      QStringLiteral("Lemon"),
        QStringLiteral("Lime"),       QStringLiteral("Lychee"),    QStringLiteral("Mango"),
        QStringLiteral("Melon"),      QStringLiteral("Nectarine"), QStringLiteral("Orange"),
        QStringLiteral("Papaya"),     QStringLiteral("Peach"),     QStringLiteral("Pear"),
        QStringLiteral("Pineapple"),  QStringLiteral("Plum"),      QStringLiteral("Pomegranate"),
        QStringLiteral("Quince"),     QStringLiteral("Raspberry"), QStringLiteral("Strawberry"),
    };
    int quantity = 7;
    for (const QString &name : names) {
        items->addItem(name, quantity);
        quantity = (quantity * 13 + 5) % 47 + 1; // varied, and the same every time
    }
}

} // namespace

/// @brief Starts the tour's application with the Sonde server (SONDE_HTTP / SONDE_LOCAL).
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("sonde-tour"));

    // The protocol on a thread of its own, so app_status answers while the main thread is
    // frozen (chapter 9); the tools still run on the main thread.
    Sonde::Server mcp(Sonde::ServerThreading::WorkerThread);
    Sonde::installWidgetsIntegration();
    Sonde::installQuickIntegration();
    Sonde::installStandardTools(mcp);
    Sonde::installQmlTools(mcp);
    mcp.listenFromEnvironment();

    // Children of the application, so the agent finds them by objectName.
    auto *items = new ItemsModel(&app);
    items->setObjectName(QStringLiteral("items"));
    addStartingItems(items);
    auto *filter = new QSortFilterProxyModel(&app);
    filter->setObjectName(QStringLiteral("itemsFilter"));
    filter->setSourceModel(items);
    filter->setFilterKeyColumn(ItemsModel::Name);
    filter->setFilterCaseSensitivity(Qt::CaseInsensitive);

    // The worker: a thread with an event loop, and its object, which has no parent there.
    // An item every 300 ms, slow enough to watch; --pace MS sets another (the smoke test's
    // tour runs faster), and --freeze MS how long the Tour menu's "Freeze" lasts.
    const auto milliseconds = [arguments = QApplication::arguments()](const QString &option,
                                                                      int otherwise) {
        const qsizetype at = arguments.indexOf(option);
        return at > 0 && at + 1 < arguments.size() ? std::max(1, arguments.at(at + 1).toInt())
                                                   : otherwise;
    };
    const int paceMs = milliseconds(QStringLiteral("--pace"), 300);
    QThread worker;
    worker.setObjectName(QStringLiteral("tour-worker"));
    auto *processor = new Processor(paceMs);
    processor->moveToThread(&worker);
    QObject::connect(&worker, &QThread::finished, processor, &QObject::deleteLater);
    QObject::connect(processor, &Processor::itemProcessed, items, [items](const QString &name) {
        items->setState(name, QStringLiteral("done"));
    });
    worker.start();
    // It isn't below anything on the main thread: hand it to Sonde, which reads it on its
    // own thread (design 0059).
    const QString roots = QStringLiteral("sonde-tour");
    Sonde::ObjectTree::addRootsProvider(roots, [processor] { return QObjectList{ processor }; });

    TourWindow window(items, filter, processor, milliseconds(QStringLiteral("--freeze"), 10000));
    window.show();
    const int status = QApplication::exec();
    Sonde::ObjectTree::addRootsProvider(roots, [] { return QObjectList(); }); // it is going
    worker.quit();
    worker.wait();
    return status;
}

#include "main.moc"
