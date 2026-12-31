// The tool catalogue's names and size (design 0027): what every session pays for.

#include "guifixture.h"
#include "server_p.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>

#include <QtCore/QSet>

#include <algorithm>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The whole tool list, compact, at most this many bytes (about 5,900 tokens).
///        Brought down from 29,500 when the tool-list test showed that short
///        descriptions work as well (design 0039, docs/field-tests/tool-list.md).
// 23,100 before app_freeze (design 0063); 23,400 before model_read's "roles" said when to
// give ["display"], measured to fix a misreading (design 0087); 23,600 before
// object_inspect's "connections" (design 0125); 23,700 before input_drag said where a QDrag
// is dropped, and took "via" (design 0134); 23,900 before model_read took "compact" (design
// 0161); 24,000 before state_wait took "still" and "settleMs" (design 0179); 24,200 before
// window_screenshot took a region (design 0182).
constexpr qsizetype kMaxListBytes = 24400;
/// @brief No one tool larger than this.
constexpr qsizetype kMaxToolBytes = 1700;
/// @brief The server's instructions, at most this many bytes (about 700 tokens): every
///        session pays for them, so they say only what no single tool's description can.
///        2,600 before the events paragraph and the signals sentence (design 0072), set to
///        what they need: the tool-list runs for 0072 found no other gap to pay for.
///        2,933 before saying an input replies once the application is still (design 0134).
constexpr qsizetype kMaxInstructionsBytes = 2972;

/// @brief Compact JSON size of @p value.
qsizetype bytes(const QJsonValue &value)
{
    return value.isArray() ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact).size()
                           : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact).size();
}

/// @brief The tools, largest first, as "name bytes" lines: printed when a limit is exceeded.
std::string sizeTable(const QJsonArray &tools)
{
    QList<QPair<qsizetype, QString>> sizes;
    for (const auto &t : tools)
        sizes.append({ bytes(t), t.toObject().value(QStringLiteral("name")).toString() });
    std::sort(sizes.begin(), sizes.end(),
              [](const auto &a, const auto &b) { return a.first > b.first; });
    QString table;
    for (const auto &[size, name] : std::as_const(sizes))
        table += QStringLiteral("  %1 %2\n").arg(name, -24).arg(size);
    return table.toStdString();
}

/// @brief The tool names in the Markdown table of @p file that starts with the line @p header.
/// They are the backticked words in column @p column (0 is the first) of each row.
QSet<QString> documentedTools(const QString &file, const QString &header, int column)
{
    QFile f(QStringLiteral(SONDE_SOURCE_DIR "/") + file);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return { };
    static const QRegularExpression name(QStringLiteral("`([a-z]+(?:_[a-z]+)+)`"));
    QSet<QString> names;
    bool inTable = false;
    for (const QString &line : QString::fromUtf8(f.readAll()).split(u'\n')) {
        if (!inTable) {
            inTable = line.trimmed() == header;
            continue;
        }
        if (!line.startsWith(u'|'))
            break;
        const QStringList cells = line.split(u'|');
        if (cells.size() <= column + 1)
            continue;
        for (auto it = name.globalMatch(cells.at(column + 1)); it.hasNext();)
            names.insert(it.next().captured(1));
    }
    return names;
}

/// @brief @p names, sorted and joined, for a failure message.
std::string listed(const QSet<QString> &names)
{
    QStringList sorted(names.begin(), names.end());
    sorted.sort();
    return sorted.join(u' ').toStdString();
}

} // namespace

TEST_F(GuiTest, ToolCatalogueStaysWithinItsBudget)
{
    // Every tool installStandardTools() and installQmlTools() register. A limit may be raised,
    // in the commit of the tool that needs it, so that the growth is a decision.
    const QJsonArray tools = client->request(QStringLiteral("tools/list"))
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    ASSERT_GE(tools.size(), 37);
    EXPECT_LE(bytes(tools), kMaxListBytes) << "the tool list is " << bytes(tools) << " bytes:\n"
                                           << sizeTable(tools);
    for (const auto &t : tools) {
        EXPECT_LE(bytes(t), kMaxToolBytes)
                << t.toObject().value(QStringLiteral("name")).toString().toStdString() << " is "
                << bytes(t) << " bytes";
    }
    EXPECT_LE(server.instructions().toUtf8().size(), kMaxInstructionsBytes)
            << "the instructions are " << server.instructions().toUtf8().size() << " bytes";
}

namespace {

/// @brief The tools' names, in the order tools/list gives them.
QStringList listedNames(LocalClient &client)
{
    QStringList names;
    for (const auto &t : client.request(QStringLiteral("tools/list"))
                                 .value(QStringLiteral("result"))
                                 .toObject()
                                 .value(QStringLiteral("tools"))
                                 .toArray())
        names << t.toObject().value(QStringLiteral("name")).toString();
    return names;
}

} // namespace

TEST_F(GuiTest, ToolsAreListedAsATypicalSessionGoes)
{
    // Design 0041. A new tool of Sonde's must be placed here too: one it doesn't rank is
    // taken for an application's and listed first, which this test catches. mark_read,
    // listed after event_wait, appears only once the process has taken a mark (design 0068).
    const QStringList expected{
        "window_list",        "window_screenshot", "object_tree",        "object_inspect",
        "object_at",          "input_click",       "input_text",         "input_keys",
        "input_scroll",       "input_drag",        "input_move",         "state_wait",
        "event_read",         "event_wait",        "model_read",         "model_locate",
        "action_list",        "object_invoke",     "object_set",         "state_snapshot",
        "state_diff",         "state_record",      "layout_explain",     "layout_overflow",
        "signal_watch",       "signal_unwatch",    "signal_trace_start", "signal_trace_stop",
        "app_info",           "app_status",        "app_stall_arm",      "app_freeze",
        "app_handover",       "window_resize",     "qml_eval",           "qml_binding",
        "ui_template_list",   "ui_open",           "ui_close",           "ui_template_save",
        "ui_template_delete",
    };
    EXPECT_EQ(listedNames(*client), expected);

    // An application's own tools come first, in the order it adds them; one it replaces
    // keeps its place.
    ToolDefinition zeta;
    zeta.name = QStringLiteral("zeta_report");
    ToolDefinition alpha;
    alpha.name = QStringLiteral("alpha_export");
    const auto none = [](const QJsonObject &) { return ToolResult::text(QString()); };
    server.addTool(zeta, none);
    server.addTool(alpha, none);
    zeta.description = QStringLiteral("Replaced.");
    server.addTool(zeta, none);
    const QStringList names = listedNames(*client);
    ASSERT_GE(names.size(), 2);
    EXPECT_EQ(names.mid(0, 2), (QStringList{ "zeta_report", "alpha_export" }));
    EXPECT_EQ(names.mid(2), expected);
}

TEST_F(GuiTest, ToolNamesFollowTheRule)
{
    // <group>_<verb>, in the groups of design 0027.
    static const QRegularExpression rule(
            QStringLiteral("^(app|window|object|layout|model|action|input|state|signal|event|mark|"
                           "qml|ui)(_[a-z]+)+$"));
    const QJsonArray tools = client->request(QStringLiteral("tools/list"))
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    for (const auto &t : tools) {
        const QString toolName = t.toObject().value(QStringLiteral("name")).toString();
        EXPECT_TRUE(rule.match(toolName).hasMatch()) << toolName.toStdString();
    }
}

TEST_F(GuiTest, AppInfoSaysWhichCatalogueThisIs)
{
    const QJsonObject info =
            call(QStringLiteral("app_info")).value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(info.value(QStringLiteral("toolCatalogue")).toInt(), 2);
    EXPECT_FALSE(info.value(QStringLiteral("sondeVersion")).toString().isEmpty());
}

TEST_F(GuiTest, DocsListEveryToolAndNoOther)
{
    // The tool tables in README.md and tools.md, against what the server registers.
    const QJsonArray tools = client->request(QStringLiteral("tools/list"))
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    QSet<QString> registered;
    for (const auto &t : tools)
        registered.insert(t.toObject().value(QStringLiteral("name")).toString());
    // Listed only once the process has taken a timing mark, which this one hasn't (0068).
    registered.insert(QStringLiteral("mark_read"));
    // Listed only where a surface takes gamepads, which a Qt application has none of (0176).
    registered.insert(QStringLiteral("input_gamepad"));

    /// @brief A tool table: its file, its header line, and the column of tool names.
    struct Table
    {
        QString file; ///< Relative to the source directory.
        QString header; ///< The table's first line.
        int column; ///< Which column names the tools (0 is the first).
    };
    const QList<Table> tables{
        { QStringLiteral("README.md"), QStringLiteral("| Group | Tools |"), 1 },
        { QStringLiteral("docs/guide/tools.md"), QStringLiteral("| Tool | Purpose |"), 0 },
    };
    for (const auto &table : tables) {
        const QSet<QString> documented = documentedTools(table.file, table.header, table.column);
        ASSERT_FALSE(documented.isEmpty()) << "no tool table in " << table.file.toStdString();
        EXPECT_TRUE((registered - documented).isEmpty())
                << table.file.toStdString() << " doesn't list " << listed(registered - documented);
        EXPECT_TRUE((documented - registered).isEmpty())
                << table.file.toStdString()
                << " lists tools that don't exist: " << listed(documented - registered);
    }
}

TEST_F(GuiTest, TheTourShowsEveryTool)
{
    // Every tool is in a chapter of examples/tour/TOUR.md, or in its list of tools left out,
    // with a reason (design 0064).
    const QJsonArray tools = client->request(QStringLiteral("tools/list"))
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    QFile f(QStringLiteral(SONDE_SOURCE_DIR "/examples/tour/TOUR.md"));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString tour = QString::fromUtf8(f.readAll());
    const auto split = tour.indexOf(QStringLiteral("\n## Tools the tour leaves out"));
    ASSERT_GT(split, 0) << "TOUR.md has no \"Tools the tour leaves out\" section";
    const QString chapters = tour.left(split);
    const QString leftOut = tour.mid(split);

    QSet<QString> registered;
    QStringList missing;
    for (const auto &t : tools) {
        const QString tool = t.toObject().value(QStringLiteral("name")).toString();
        registered.insert(tool);
        const QRegularExpression word(QStringLiteral("\\b%1\\b").arg(tool));
        if (!word.match(chapters).hasMatch() && !word.match(leftOut).hasMatch())
            missing << tool;
    }
    EXPECT_TRUE(missing.isEmpty()) << "TOUR.md neither shows nor leaves out: "
                                   << missing.join(QStringLiteral(", ")).toStdString();

    // What it leaves out are tools, and none of them is in a chapter after all.
    static const QRegularExpression named(QStringLiteral("`([a-z]+(?:_[a-z]+)+)`"));
    for (auto it = named.globalMatch(leftOut); it.hasNext();) {
        const QString leftOutTool = it.next().captured(1);
        EXPECT_TRUE(registered.contains(leftOutTool))
                << "TOUR.md leaves out " << leftOutTool.toStdString() << ", which isn't a tool";
        EXPECT_FALSE(QRegularExpression(QStringLiteral("\\b%1\\b").arg(leftOutTool))
                             .match(chapters)
                             .hasMatch())
                << "TOUR.md leaves out " << leftOutTool.toStdString() << ", but a chapter shows it";
    }
}

TEST_F(GuiTest, EveryToolHasTheProfileItsDesignGives)
{
    // Design 0081's table. A new tool goes in one of these lists, so that its profile is
    // chosen, not left to its readOnlyHint.
    const QStringList monitor{ QStringLiteral("app_info"),   QStringLiteral("app_status"),
                               QStringLiteral("event_read"), QStringLiteral("event_wait"),
                               QStringLiteral("mark_read"),  QStringLiteral("object_inspect") };
    const QStringList observe{
        QStringLiteral("window_list"),       QStringLiteral("window_screenshot"),
        QStringLiteral("object_tree"),       QStringLiteral("object_at"),
        QStringLiteral("model_read"),        QStringLiteral("action_list"),
        QStringLiteral("state_wait"),        QStringLiteral("state_snapshot"),
        QStringLiteral("state_diff"),        QStringLiteral("state_record"),
        QStringLiteral("layout_explain"),    QStringLiteral("layout_overflow"),
        QStringLiteral("qml_binding"),       QStringLiteral("signal_watch"),
        QStringLiteral("signal_unwatch"),    QStringLiteral("signal_trace_start"),
        QStringLiteral("signal_trace_stop"), QStringLiteral("app_stall_arm"),
        QStringLiteral("ui_template_list"),
    };
    const auto catalog = ServerPrivate::get(&server)->currentCatalog();
    for (auto it = catalog->toolProfiles.cbegin(); it != catalog->toolProfiles.cend(); ++it) {
        ToolProfile expected = ToolProfile::Full;
        if (monitor.contains(it.key())) {
            expected = ToolProfile::Monitor;
        } else if (observe.contains(it.key())) {
            expected = ToolProfile::Observe;
        }
        EXPECT_EQ(toolProfileName(it.value()).toStdString(),
                  toolProfileName(expected).toStdString())
                << it.key().toStdString();
        // A tool that says it changes nothing isn't left at full.
        if (catalog->tools.value(it.key())
                    .annotations.value(QStringLiteral("readOnlyHint"))
                    .toBool()) {
            EXPECT_NE(expected, ToolProfile::Full) << it.key().toStdString();
        }
    }
}

TEST_F(GuiTest, WindowToolsAloneStillGiveAppInfo)
{
    // app_info came from installWindowTools() before design 0156: an application that
    // installs the tool sets it wants, without the introspection tools, keeps it.
    Server alone;
    installWindowTools(alone);
    EXPECT_TRUE(alone.hasTool(QStringLiteral("app_info")));
}
