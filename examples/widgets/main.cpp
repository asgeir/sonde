/// @file main.cpp
/// @brief Qt Widgets demo application with the Sonde debug server embedded.

// A small Qt Widgets application with the Sonde debug server embedded.
//
//   sonde-widgets-demo [--port 8765] [--local sonde-widgets-demo]
//
// Then, for example:
//   claude mcp add --transport http widgets-demo http://127.0.0.1:8765/mcp
//   claude mcp add widgets-demo -- sonde-bridge --wait sonde-widgets-demo

#include <sonde/guitools.h>
#include <sonde/itemviews.h>
#ifdef SONDE_DEMO_QML_WINDOWS
#  include <sonde/qmltools.h>
#endif
#include <sonde/server.h>
#include <sonde/widgetsintegration.h>

#include <QtCore/QCommandLineParser>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtCore/QLoggingCategory>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QVBoxLayout>

Q_LOGGING_CATEGORY(lcDemo, "demo.ui")

/// @brief Colour swatches the view paints itself, with no item model: model_read reads
///        them through the rows provider main() registers (design 0101).
class SwatchStrip : public QWidget
{
public:
    /// @brief One swatch: its name and colour.
    struct Swatch
    {
        QString name; ///< What the user sees.
        QColor colour; ///< What it paints.
    };

    SwatchStrip()
    {
        setObjectName(QStringLiteral("swatchStrip"));
        setFixedHeight(kHeight);
    }

    /// @brief The swatches, in the order shown.
    const QList<Swatch> &swatches() const { return m_swatches; }
    /// @brief The selected swatch, or -1.
    int selected() const { return m_selected; }
    /// @brief Where swatch @p i is, in the strip's coordinates.
    QRect swatchRect(int i) const
    {
        const int w = width() / static_cast<int>(m_swatches.size());
        return { i * w, 0, w, kHeight };
    }

protected:
    /// @brief Paints each swatch with its name.
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QPainter p(this);
        for (int i = 0; i < m_swatches.size(); ++i) {
            p.fillRect(swatchRect(i).adjusted(2, 2, -2, -2), m_swatches.at(i).colour);
            p.setPen(i == m_selected ? Qt::white : Qt::black);
            p.drawText(swatchRect(i), Qt::AlignCenter, m_swatches.at(i).name);
        }
    }
    /// @brief Selects the swatch clicked.
    void mousePressEvent(QMouseEvent *event) override
    {
        for (int i = 0; i < m_swatches.size(); ++i) {
            if (swatchRect(i).contains(event->position().toPoint())) {
                m_selected = i;
                qCInfo(lcDemo) << "Swatch" << m_swatches.at(i).name;
                update();
            }
        }
    }

private:
    static constexpr int kHeight = 32; ///< The strip's height.
    /// @brief The swatches, in the order shown.
    QList<Swatch> m_swatches{ { QStringLiteral("Coral"), QColor(0xff7f50) },
                              { QStringLiteral("Teal"), QColor(0x008080) },
                              { QStringLiteral("Gold"), QColor(0xffd700) } };
    int m_selected = -1; ///< The selected swatch.
};

/// @brief The swatch strip's rows for model_read: each swatch's name and colour.
std::optional<Sonde::ItemViews::Rows> swatchRows(const QObject *view, int first, int count)
{
    // SwatchStrip has no Q_OBJECT, so it is known by its name (Sonde builds without RTTI too).
    if (view->objectName() != QLatin1StringView("swatchStrip"))
        return std::nullopt;
    const auto *strip = static_cast<const SwatchStrip *>(view);
    Sonde::ItemViews::Rows rows;
    rows.total = static_cast<int>(strip->swatches().size());
    rows.headers = { QStringLiteral("Name"), QStringLiteral("Colour") };
    for (int i = first; i < rows.total && rows.rows.size() < count; ++i) {
        const SwatchStrip::Swatch &s = strip->swatches().at(i);
        rows.rows << Sonde::ItemViews::Row{
            { s.name, s.colour.name() }, strip->swatchRect(i), i == strip->selected(), false, { }
        };
    }
    return rows;
}

/// @brief Demo window: a small form whose actions log through the "demo.ui" category.
class MainWindow : public QMainWindow
{
public:
    MainWindow()
    {
        setObjectName(QStringLiteral("mainWindow"));
        setWindowTitle(QStringLiteral("Sonde Widgets Demo"));

        auto *central = new QWidget;
        auto *form = new QFormLayout;

        auto *name = new QLineEdit;
        name->setObjectName(QStringLiteral("nameEdit"));
        name->setPlaceholderText(QStringLiteral("Your name"));
        form->addRow(QStringLiteral("Name:"), name);

        auto *color = new QComboBox;
        color->setObjectName(QStringLiteral("colorCombo"));
        color->addItems({ QStringLiteral("Red"), QStringLiteral("Green"), QStringLiteral("Blue") });
        form->addRow(QStringLiteral("Color:"), color);

        form->addRow(QStringLiteral("Swatch:"), new SwatchStrip);

        auto *volume = new QSlider(Qt::Horizontal);
        volume->setObjectName(QStringLiteral("volumeSlider"));
        volume->setRange(0, 100);
        form->addRow(QStringLiteral("Volume:"), volume);

        auto *shout = new QCheckBox(QStringLiteral("Shout"));
        shout->setObjectName(QStringLiteral("shoutCheck"));
        form->addRow(QString(), shout);

        auto *greet = new QPushButton(QStringLiteral("&Greet"));
        greet->setObjectName(QStringLiteral("greetButton"));
        greet->setDefault(true);

        auto *greeting = new QLabel(QStringLiteral("Nobody greeted yet."));
        greeting->setObjectName(QStringLiteral("greetingLabel"));

        auto *history = new QListWidget;
        history->setObjectName(QStringLiteral("historyList"));

        auto *layout = new QVBoxLayout(central);
        layout->addLayout(form);
        layout->addWidget(greet);
        layout->addWidget(greeting);
        layout->addWidget(history);
        setCentralWidget(central);

        const auto doGreet = [name, shout, greeting, history, color, this] {
            QString text =
                    QStringLiteral("Hello, %1!")
                            .arg(name->text().isEmpty() ? QStringLiteral("world") : name->text());
            if (shout->isChecked())
                text = text.toUpper();
            greeting->setText(text);
            history->addItem(text);
            qCInfo(lcDemo) << "Greeted" << name->text() << "in" << color->currentText();
            statusBar()->showMessage(QStringLiteral("Greeted %1 time(s)").arg(history->count()));
        };
        connect(greet, &QPushButton::clicked, this, doGreet);
        connect(name, &QLineEdit::returnPressed, this, doGreet);
        connect(color, &QComboBox::currentTextChanged, this,
                [](const QString &c) { qCDebug(lcDemo) << "Color changed to" << c; });
        connect(volume, &QSlider::valueChanged, this, [](int v) {
            if (v > 90)
                qCWarning(lcDemo) << "Volume dangerously high:" << v;
        });

        QMenu *file = menuBar()->addMenu(QStringLiteral("&File"));
        QAction *clear = file->addAction(QStringLiteral("&Clear history"),
                                         QKeySequence(QStringLiteral("Ctrl+L")), this, [=] {
                                             history->clear();
                                             qCInfo(lcDemo) << "History cleared";
                                         });
        clear->setObjectName(QStringLiteral("clearAction"));
        file->addAction(QStringLiteral("&About"), this, [this] {
            QMessageBox::about(this, QStringLiteral("About"), QStringLiteral("Sonde demo"));
        });

        statusBar()->showMessage(QStringLiteral("Ready"));
        resize(420, 460);
    }
};

/// @brief Starts the demo with MCP listeners from SONDE_* variables or --port/--local.
int main(int argc, char **argv)
{
    const QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("sonde-widgets-demo"));
    QApplication::setApplicationVersion(QStringLiteral("1.0"));
    QLoggingCategory::setFilterRules(QStringLiteral("demo.*.debug=true"));

    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption portOption(QStringLiteral("port"),
                                        QStringLiteral("HTTP port (0 = disabled)."),
                                        QStringLiteral("port"), QStringLiteral("8765"));
    const QCommandLineOption localOption(
            QStringLiteral("local"), QStringLiteral("Local socket name (empty = disabled)."),
            QStringLiteral("name"), QStringLiteral("sonde-widgets-demo"));
    parser.addOptions({ portOption, localOption });
    parser.process(app);

    // --- the drop-in part ---------------------------------------------------
    Sonde::Server mcp;
    Sonde::installWidgetsIntegration();
    Sonde::installStandardTools(mcp);
    Sonde::ItemViews::addRowsProvider(QStringLiteral("swatches"), swatchRows);
#ifdef SONDE_DEMO_QML_WINDOWS
    Sonde::installQmlTools(mcp); // qml_eval, qml_binding, ui_open, ui_close
#endif
    if (!mcp.listenFromEnvironment()) {
        if (const quint16 port = parser.value(portOption).toUShort())
            mcp.listenHttp(QHostAddress::LocalHost, port);
        if (const QString name = parser.value(localOption); !name.isEmpty())
            mcp.listenLocal(name);
    }
    if (mcp.isListeningHttp())
        qInfo("MCP (HTTP):  %s", qPrintable(mcp.httpUrl().toString()));
    if (mcp.isListeningLocal())
        qInfo("MCP (local): %s", qPrintable(mcp.localServerName()));
    // ------------------------------------------------------------------------

    MainWindow window;
    window.show();
    return QApplication::exec();
}
