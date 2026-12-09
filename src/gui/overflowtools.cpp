/// @file overflowtools.cpp
/// @brief The layout_overflow tool: which items below an object stick out of it (design 0017).

#include "overflowtools_p.h"
#include "showntext_p.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtGui/QWindow>

#include <algorithm>
#include <array>
#include <iterator>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief Default number of levels below the root that are searched.
constexpr int kDefaultDepth = 32;
/// @brief Default number of items listed.
constexpr int kDefaultMaxItems = 50;
/// @brief Default overflow below which nothing is reported, in pixels.
constexpr double kDefaultTolerance = 0.5;

/// @brief How far a rectangle goes past another, per side (0 where it doesn't).
struct Excess
{
    std::array<double, 4> sides{ }; ///< Left, top, right, bottom.

    /// @brief How far @p r goes past @p box, less @p allowed on each side.
    static Excess of(const QRectF &r, const QRectF &box, const QMarginsF &allowed = { })
    {
        return { { qMax(0.0, box.left() - r.left() - allowed.left()),
                   qMax(0.0, box.top() - r.top() - allowed.top()),
                   qMax(0.0, r.right() - box.right() - allowed.right()),
                   qMax(0.0, r.bottom() - box.bottom() - allowed.bottom()) } };
    }

    /// @brief The sides past @p tolerance in both this and @p other, with this one's amounts.
    Excess where(const Excess &other, double tolerance) const
    {
        Excess e;
        for (size_t i = 0; i < sides.size(); ++i) {
            if (sides.at(i) > tolerance && other.sides.at(i) > tolerance)
                e.sides.at(i) = sides.at(i);
        }
        return e;
    }

    /// @brief Whether any side is past @p tolerance.
    bool any(double tolerance) const
    {
        return std::any_of(sides.cbegin(), sides.cend(),
                           [tolerance](double v) { return v > tolerance; });
    }

    /// @brief The largest side.
    double largest() const { return *std::max_element(sides.cbegin(), sides.cend()); }

    /// @brief "bottom +412 px, right +3 px".
    QString text() const
    {
        static const std::array<const char *, 4> names{ "left", "top", "right", "bottom" };
        QStringList parts;
        for (size_t i = 0; i < sides.size(); ++i) {
            if (sides.at(i) > 0) {
                parts << QStringLiteral("%1 +%2 px")
                                 .arg(QLatin1StringView(names.at(i)))
                                 .arg(qRound(sides.at(i)));
            }
        }
        return parts.join(QStringLiteral(", "));
    }
};

/// @brief "380x280 at 10,10".
QString rectText(const QRectF &r)
{
    return QStringLiteral("%1x%2 at %3,%4")
            .arg(qRound(r.width()))
            .arg(qRound(r.height()))
            .arg(qRound(r.x()))
            .arg(qRound(r.y()));
}

/// @brief A clipping ancestor: the object and its rectangle.
struct Clipper
{
    QObject *object; ///< The ancestor.
    QRectF rect; ///< Its rectangle in window coordinates.
};

/// @brief One item found.
struct Finding
{
    /// @brief Which list it goes in.
    enum Kind : std::uint8_t {
        Overflow, ///< Past the box and its parent.
        Scrollable, ///< Past the root, but inside a scrolling view's content.
        ParentOnly, ///< Past its parent only.
    };
    Kind kind = Overflow; ///< Which list.
    QObject *object = nullptr; ///< The item.
    QObject *parent = nullptr; ///< Its parent (for ParentOnly).
    QObject *scrollView = nullptr; ///< The scrolling view it is in (for Scrollable).
    Excess excess; ///< How far, per side.
    QStringList causes; ///< What placed it.
    QString visibility; ///< "clipped by ...", "drawn outside", or empty.
    bool decoration = false; ///< Looks like a decoration.
    int descendants = 0; ///< Visible items below it.

    /// @brief The line for the reply, without indentation.
    QString line() const
    {
        QString s = describeBrief(object) + QStringLiteral(": ") + excess.text();
        if (kind == ParentOnly)
            s += QStringLiteral(" of ") + describeBrief(parent);
        if (kind == Scrollable)
            s += QStringLiteral(", inside ") + describeBrief(scrollView);
        if (!causes.isEmpty())
            s += QStringLiteral(" (%1)").arg(causes.join(QStringLiteral("; ")));
        if (!visibility.isEmpty())
            s += QStringLiteral(", ") + visibility;
        if (descendants > 0)
            s += QStringLiteral(" (+%1 descendant(s))").arg(descendants);
        if (decoration)
            s += QStringLiteral(" (decoration?)");
        return s;
    }
};

/// @brief A text found below the root, for overlaps.
struct ShownTextItem
{
    QObject *object = nullptr; ///< The item that draws it.
    QRectF rect; ///< Where it can be seen: its text, less what clipping ancestors cut off.
};

/// @brief Two texts drawn over each other.
struct Overlap
{
    QObject *first = nullptr; ///< The one earlier in the tree.
    QObject *second = nullptr; ///< The later one.
    QRectF rect; ///< Where they overlap, in window coordinates.
    double share = 0; ///< That area's share of the smaller text's.
};

/// @brief The area of @p r.
double areaOf(const QRectF &r)
{
    return r.width() * r.height();
}

/// @brief Whether @p a is an ancestor of @p b.
bool isAncestor(const QObject *a, const QObject *b)
{
    for (const QObject *o = b->parent(); o; o = o->parent()) {
        if (o == a)
            return true;
    }
    return false;
}

/// @brief The pairs of @p texts drawn over each other by more than @p tolerance each way,
///        most overlapped first. A text inside another (a label in a field) is placed there
///        on purpose, so pairs where one is an ancestor of the other are left out.
QList<Overlap> overlapsOf(const QList<ShownTextItem> &texts, double tolerance)
{
    QList<Overlap> found;
    for (qsizetype i = 0; i < texts.size(); ++i) {
        for (qsizetype j = i + 1; j < texts.size(); ++j) {
            const ShownTextItem &a = texts.at(i);
            const ShownTextItem &b = texts.at(j);
            const QRectF both = a.rect.intersected(b.rect);
            if (both.width() <= tolerance || both.height() <= tolerance
                || isAncestor(a.object, b.object) || isAncestor(b.object, a.object)) {
                continue;
            }
            const double smaller = qMin(areaOf(a.rect), areaOf(b.rect));
            found << Overlap{ a.object, b.object, both, smaller > 0 ? areaOf(both) / smaller : 1 };
        }
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const Overlap &a, const Overlap &b) { return a.share > b.share; });
    return found;
}

/// @brief {"x", "y", "width", "height"}, rounded to pixels.
QJsonObject rectJson(const QRectF &r)
{
    return { { QStringLiteral("x"), qRound(r.x()) },
             { QStringLiteral("y"), qRound(r.y()) },
             { QStringLiteral("width"), qRound(r.width()) },
             { QStringLiteral("height"), qRound(r.height()) } };
}

/// @brief The walk below the root.
class OverflowWalk
{
public:
    /// @brief A walk in @p window with the tool's limits.
    OverflowWalk(QWindow *window, const QRectF &rootRect, int maxDepth, double tolerance)
        : m_window(window), m_rootRect(rootRect), m_maxDepth(maxDepth), m_tolerance(tolerance)
    {
    }

    /// @brief Also collects the texts shown below the root, for overlaps.
    void collectTexts() { m_collectTexts = true; }

    /// @brief The texts shown below the root, in tree order (if collectTexts() was called).
    const QList<ShownTextItem> &texts() const { return m_texts; }

    /// @brief Where the walk is: the box, the parent, its facts and the clipping ancestors.
    struct Context
    {
        QObject *parent = nullptr; ///< The parent of the items visited.
        QRectF parentRect; ///< Its rectangle.
        OverflowFacts parentFacts; ///< What its integration says about it.
        QRectF box; ///< What the items are measured against.
        QObject *scrollView = nullptr; ///< The scrolling view whose content the box is, or nullptr.
        QList<Clipper> clippers; ///< Clipping ancestors, nearest last.
    };

    /// @brief Visits the children of @p ctx.parent. @return The number of visible items below it.
    int visit(const Context &ctx, int depth)
    {
        if (depth >= m_maxDepth)
            return 0;
        int count = 0;
        const QObjectList kids = children(ctx.parent);
        for (QObject *child : kids) {
            const auto where = Gui::objectGeometry(child);
            if (!where || where->window != m_window)
                continue;
            const QRectF r = where->rect;
            ++count;
            if (m_collectTexts)
                addText(child, ctx.clippers);
            const OverflowFacts facts = Gui::overflowFacts(child).value_or(OverflowFacts{ });
            Context inner{ child, r, facts, ctx.box, ctx.scrollView, ctx.clippers };
            if (facts.clips)
                inner.clippers << Clipper{ child, r };
            if (child == ctx.parentFacts.scrolledContent) {
                // A scrolling view's content is meant to be larger than the view: what
                // goes past the root can be reached by scrolling, and the content's own
                // rectangle is the box inside it.
                inner.box = r;
                inner.scrollView = ctx.parent;
                count += visitBelow(checkScrolled(ctx, child, r), inner, depth);
                continue;
            }
            count += visitBelow(check(ctx, child, r, facts), inner, depth);
        }
        return count;
    }

    /// @brief What was found, in the order of the reply.
    QList<Finding> findings() const
    {
        QList<Finding> sorted = m_findings;
        std::stable_sort(sorted.begin(), sorted.end(), [](const Finding &a, const Finding &b) {
            if (a.kind != b.kind)
                return a.kind < b.kind;
            if (a.decoration != b.decoration)
                return !a.decoration;
            return a.excess.largest() > b.excess.largest();
        });
        return sorted;
    }

private:
    /// @brief Records the text @p child shows, where @p clippers let it be seen.
    void addText(QObject *child, const QList<Clipper> &clippers)
    {
        const auto shown = ShownText::forObject(child);
        if (!shown)
            return;
        QRectF r = *shown;
        for (const Clipper &c : clippers)
            r = r.intersected(c.rect);
        if (!r.isEmpty())
            m_texts << ShownTextItem{ child, r };
    }

    /// @brief Visits below @p inner.parent, and records the count on finding @p at (if >= 0).
    /// @return The number of visible items below it.
    int visitBelow(qsizetype at, const Context &inner, int depth)
    {
        const int below = visit(inner, depth + 1);
        if (at >= 0)
            std::next(m_findings.begin(), at)->descendants = below;
        return below;
    }

    /// @brief Records @p child if it overflows. @return Its index in m_findings, or -1.
    qsizetype check(const Context &ctx, QObject *child, const QRectF &r, const OverflowFacts &facts)
    {
        const Excess pastParent = Excess::of(r, ctx.parentRect, facts.allowed);
        if (!pastParent.any(m_tolerance))
            return -1;
        Finding f;
        f.object = child;
        f.parent = ctx.parent;
        f.decoration = facts.decoration;
        f.causes = facts.causes + geometryCauses(r, ctx.parentRect);
        f.excess = Excess::of(r, ctx.box).where(pastParent, m_tolerance);
        const Excess pastRoot = Excess::of(r, m_rootRect).where(pastParent, m_tolerance);
        if (f.excess.any(m_tolerance)) {
            f.kind = Finding::Overflow;
        } else if (ctx.scrollView && pastRoot.any(m_tolerance)) {
            f.kind = Finding::Scrollable;
            f.scrollView = ctx.scrollView;
            f.excess = pastRoot;
        } else {
            f.kind = Finding::ParentOnly;
            f.excess = pastParent;
        }
        if (f.kind != Finding::ParentOnly)
            f.visibility = visibility(ctx.clippers, r, f.excess);
        m_findings << f;
        return m_findings.size() - 1;
    }

    /// @brief Records the content @p child of scrolling view ctx.parent if it goes past the root.
    /// @return Its index in m_findings, or -1.
    qsizetype checkScrolled(const Context &ctx, QObject *child, const QRectF &r)
    {
        Finding f;
        f.kind = Finding::Scrollable;
        f.object = child;
        f.parent = ctx.parent;
        f.scrollView = ctx.parent;
        f.excess = Excess::of(r, m_rootRect);
        if (!f.excess.any(m_tolerance))
            return -1;
        f.excess = f.excess.where(f.excess, m_tolerance);
        f.visibility = visibility(ctx.clippers, r, f.excess);
        m_findings << f;
        return m_findings.size() - 1;
    }

    /// @brief What geometry alone says placed @p r outside @p parent.
    QStringList geometryCauses(const QRectF &r, const QRectF &parent) const
    {
        QStringList causes;
        if (r.left() < parent.left() - m_tolerance)
            causes << QStringLiteral("x %1").arg(qRound(r.left() - parent.left()));
        if (r.top() < parent.top() - m_tolerance)
            causes << QStringLiteral("y %1").arg(qRound(r.top() - parent.top()));
        if (r.width() > parent.width() + m_tolerance) {
            causes << QStringLiteral("width %1 > parent %2")
                              .arg(qRound(r.width()))
                              .arg(qRound(parent.width()));
        }
        if (r.height() > parent.height() + m_tolerance) {
            causes << QStringLiteral("height %1 > parent %2")
                              .arg(qRound(r.height()))
                              .arg(qRound(parent.height()));
        }
        return causes;
    }

    /// @brief "clipped by X (62% visible)" for the nearest clipping ancestor, else "drawn
    ///        outside". Where @p r goes past that ancestor by other amounts than @p excess, the
    ///        line's own numbers, which are past the object asked about: "clipped by X, right
    ///        +42 px past it (34% visible)", so how much X cuts off is never read from those.
    QString visibility(const QList<Clipper> &clippers, const QRectF &r, const Excess &excess) const
    {
        if (clippers.isEmpty())
            return QStringLiteral("drawn outside");
        const Clipper &c = clippers.constLast();
        const QRectF shown = r.intersected(c.rect);
        const double area = r.width() * r.height();
        const double visible = area > 0 ? shown.width() * shown.height() / area : 1.0;
        const Excess pastClipper = Excess::of(r, c.rect);
        const Excess cut = pastClipper.where(pastClipper, m_tolerance);
        const QString past = cut.text() == excess.text() || !cut.any(m_tolerance)
                ? QString()
                : QStringLiteral(", %1 past it").arg(cut.text());
        return QStringLiteral("clipped by %1%2 (%3% visible)")
                .arg(describeBrief(c.object), past)
                .arg(qRound(visible * 100));
    }

    QWindow *m_window; ///< The root's window; items elsewhere are skipped.
    QRectF m_rootRect; ///< The root's rectangle.
    int m_maxDepth; ///< Levels searched.
    double m_tolerance; ///< Overflow ignored below this.
    QList<Finding> m_findings; ///< What was found, in tree order.
    bool m_collectTexts = false; ///< Whether texts are collected.
    QList<ShownTextItem> m_texts; ///< The texts shown, in tree order.
};

/// @brief The "Open popups:" lines for popups that go past their bounds.
QStringList popupLines(QObject *root, double tolerance)
{
    QStringList lines;
    const QList<OpenPopup> popups = Gui::openPopups(root);
    for (const OpenPopup &p : popups) {
        const Excess e = Excess::of(p.rect, p.bounds);
        if (!e.any(tolerance))
            continue;
        lines << QStringLiteral("  %1 (from %2): %3 outside %4")
                         .arg(describeBrief(p.popup), describeBrief(p.opener), e.text(),
                              p.boundsName);
    }
    return lines;
}

/// @brief layout_overflow's result with overlaps: @p found as data, at most @p maxItems,
///        and @p lines with a summary of them as the message.
ToolResult overlapResult(const QList<Overlap> &found, int maxItems, QStringList lines)
{
    QJsonArray pairs;
    for (const Overlap &o : found.first(qMin<qsizetype>(found.size(), maxItems))) {
        pairs.append(QJsonObject{
                { QStringLiteral("objects"), QJsonArray{ describe(o.first), describe(o.second) } },
                { QStringLiteral("rect"), rectJson(o.rect) },
                { QStringLiteral("share"), qRound(o.share * 100) / 100.0 },
        });
    }
    QJsonObject data{ { QStringLiteral("overlaps"), pairs } };
    if (found.isEmpty()) {
        lines << QStringLiteral("No texts are drawn over each other.");
    } else {
        const Overlap &most = found.constFirst();
        lines << QStringLiteral("%1 pair(s) of texts drawn over each other (see overlaps); the "
                                "most: %2 and %3, %4% of the smaller.")
                         .arg(found.size())
                         .arg(describeBrief(most.first), describeBrief(most.second))
                         .arg(qRound(most.share * 100));
    }
    if (found.size() > pairs.size()) {
        data.insert(QStringLiteral("more"), found.size() - pairs.size());
        lines << QStringLiteral("... and %1 more (raise maxItems)")
                         .arg(found.size() - pairs.size());
    }
    return ToolResult::structured(data).setMessage(lines.join(QLatin1Char('\n')));
}

/// @brief The layout_overflow tool.
ToolResult layoutOverflow(const QJsonObject &args)
{
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found)
        return ToolResult::error(found.error().message);
    QObject *root = *found;
    const auto where = Gui::objectGeometry(root);
    if (!where) {
        return ToolResult::error(
                QStringLiteral("%1 has no geometry: it is hidden, or not a widget, item or window")
                        .arg(describe(root)));
    }
    const auto [window, rootRect] = *where;
    const int depth = qBound(1, args.value(QStringLiteral("depth")).toInt(kDefaultDepth), 256);
    const int maxItems =
            qBound(1, args.value(QStringLiteral("maxItems")).toInt(kDefaultMaxItems), 1000);
    const double tolerance =
            qMax(0.0, args.value(QStringLiteral("tolerance")).toDouble(kDefaultTolerance));
    const bool scrollable = args.value(QStringLiteral("scrollable")).toBool(false);
    const bool overlaps = args.value(QStringLiteral("overlaps")).toBool(false);

    OverflowWalk walk(window, rootRect, depth, tolerance);
    if (overlaps)
        walk.collectTexts();
    OverflowWalk::Context ctx{
        root, rootRect, Gui::overflowFacts(root).value_or(OverflowFacts{ }), rootRect, nullptr, { }
    };
    if (ctx.parentFacts.clips)
        ctx.clippers << Clipper{ root, rootRect };
    walk.visit(ctx, 0);

    QList<Finding> findings = walk.findings();
    if (!scrollable) {
        findings.removeIf([](const Finding &f) { return f.kind == Finding::Scrollable; });
    }
    const QString rootText = QStringLiteral("%1 (%2)").arg(describeBrief(root), rectText(rootRect));
    const auto overflowing =
            std::count_if(findings.cbegin(), findings.cend(),
                          [](const Finding &f) { return f.kind == Finding::Overflow; });
    QStringList lines{
        overflowing > 0 ? QStringLiteral("%1 item(s) overflow %2:").arg(overflowing).arg(rootText)
                        : QStringLiteral("Nothing overflows %1.").arg(rootText)
    };
    static const std::array<const char *, 3> headings{ nullptr, "Reachable by scrolling:",
                                                       "Outside their parent only:" };
    int listed = 0;
    int kind = Finding::Overflow;
    for (const Finding &f : std::as_const(findings)) {
        if (listed == maxItems) {
            lines << QStringLiteral("... and %1 more (raise maxItems)")
                             .arg(findings.size() - listed);
            break;
        }
        if (f.kind != kind && headings.at(f.kind))
            lines << QString::fromLatin1(headings.at(f.kind));
        kind = f.kind;
        lines << QStringLiteral("  ") + f.line();
        ++listed;
    }
    const QStringList popups = popupLines(root, tolerance);
    if (!popups.isEmpty())
        lines << QStringLiteral("Open popups:") << popups;
    if (!overlaps)
        return ToolResult::text(lines.join(QLatin1Char('\n')));
    return overlapResult(overlapsOf(walk.texts(), tolerance), maxItems, lines);
}

} // namespace

void installLayoutOverflow(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("layout_overflow");
    def.title = QStringLiteral("Layout overflow");
    def.description = QStringLiteral(
            "Which widgets or Qt Quick items below an object stick out of it: the side, how "
            "far, why (a negative position or margin, larger than the parent) and whether "
            "they are clipped.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(
                              JsonType::String,
                              QStringLiteral("Object spec of the panel or window to check.")) },
                    { QStringLiteral("depth"),
                      Schema::property(JsonType::Integer, QStringLiteral("Levels to search.")) },
                    { QStringLiteral("maxItems"),
                      Schema::property(JsonType::Integer, QStringLiteral("Most items listed.")) },
                    { QStringLiteral("tolerance"),
                      Schema::property(JsonType::Number,
                                       QStringLiteral("Ignore up to this many pixels.")) },
                    { QStringLiteral("scrollable"),
                      Schema::property(
                              JsonType::Boolean,
                              QStringLiteral("Include overflow that scrolling can reach.")) },
                    { QStringLiteral("overlaps"),
                      Schema::property(JsonType::Boolean,
                                       QStringLiteral("Also list texts drawn over each other: "
                                                      "where, and the share of the smaller.")) },
            },
            { QStringLiteral("object") });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, layoutOverflow);
}

} // namespace Sonde
