/// @file handover.cpp
/// @brief The hand-over panel's state, the app_handover tool and the `handover` event
///        source (design 0048).

#include "handover_p.h"

#include "eventsource_p.h"

#include "inputtools_p.h"
#include "reproscript_p.h"

#include "server_p.h"

#include <sonde/eventsource.h>
#include <sonde/guiintegration.h>
#include <sonde/schema.h>
#include <sonde/server.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSet>
#include <QtGui/QGuiApplication>

#include <algorithm>
#include <array>
#include <utility>

namespace Sonde {

namespace {

/// @brief The tools refused while the user has control: those that act on the application.
const QSet<QString> &actingTools()
{
    static const QSet<QString> tools{
        QStringLiteral("input_click"),   QStringLiteral("input_move"), QStringLiteral("input_drag"),
        QStringLiteral("input_scroll"),  QStringLiteral("input_keys"), QStringLiteral("input_text"),
        QStringLiteral("object_invoke"), QStringLiteral("object_set"), QStringLiteral("qml_eval"),
        QStringLiteral("window_resize"),
    };
    return tools;
}

/// @brief The four corners, as `corner` takes them.
const std::array<QLatin1StringView, 4> kCorners{
    QLatin1StringView("bottomRight"),
    QLatin1StringView("bottomLeft"),
    QLatin1StringView("topRight"),
    QLatin1StringView("topLeft"),
};

/// @brief Every server's state, for covers().
QList<QPointer<HandoverState>> &states()
{
    static QList<QPointer<HandoverState>> list;
    return list;
}

/// @brief The `handover` event source of @p server, or nullptr.
EventSource *handoverSource(const Server &server)
{
    const auto sources = server.eventSources();
    const auto it = std::find_if(sources.cbegin(), sources.cend(), [](const EventSource *s) {
        return s->name() == QLatin1StringView("handover");
    });
    return it == sources.cend() ? nullptr : *it;
}

} // namespace

HandoverState::HandoverState(Server *server) : QObject(server), m_server(server)
{
    states().append(this);
}

void HandoverState::setCorner(const QString &corner)
{
    if (corner == m_corner
        || std::none_of(kCorners.cbegin(), kCorners.cend(),
                        [&corner](QLatin1StringView c) { return corner == c; })) {
        return;
    }
    m_corner = corner;
    Q_EMIT changed();
}

void HandoverState::setFolded(bool folded)
{
    if (folded == m_folded)
        return;
    m_folded = folded;
    Q_EMIT changed();
}

void HandoverState::setByAgent(const QString &turn, const QString &message, bool question)
{
    m_bug = Bug::None; // a finished bug recording's panel is the agent's again
    m_bugFolder.clear();
    m_turn = turn == QLatin1StringView("user") && question ? QStringLiteral("question") : turn;
    m_tookBack = false;
    m_message = message;
    m_time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    m_folded = false;
    buttonsChanged();
    updateHeldTools();
    Q_EMIT changed();
}

QString HandoverState::startRecording()
{
    QString why = Recording::startForHandover(*m_server);
    if (!why.isEmpty())
        return why;
    m_recording = true;
    buttonsChanged();
    Q_EMIT changed();
    return { };
}

QJsonObject HandoverState::stopRecording()
{
    if (!m_recording)
        return { };
    m_recording = false;
    return Recording::stopForHandover(*m_server);
}

void HandoverState::handToWithoutRecording(const QString &reply)
{
    if (!m_recording)
        return;
    stopRecording();
    m_discarded = true;
    handTo(QStringLiteral("agent"), reply);
    m_discarded = false;
}

namespace {

/// @brief See HandoverState::setApplicationStateForTests().
std::optional<Qt::ApplicationState> &applicationStateForTests()
{
    static std::optional<Qt::ApplicationState> state;
    return state;
}

/// @brief Whether a press may activate the panel's window: only while the application is
///        active, so a press handled after the user went elsewhere leaves them there
///        (design 0171).
bool activationAllowed()
{
    return applicationStateForTests().value_or(QGuiApplication::applicationState())
            == Qt::ApplicationActive;
}

} // namespace

void HandoverState::setApplicationStateForTests(std::optional<Qt::ApplicationState> state)
{
    applicationStateForTests() = state;
}

void HandoverState::handTo(const QString &to, const QString &reply)
{
    const bool toAgent = to == QLatin1StringView("agent");
    if (toAgent == !userHasControl())
        return; // a second press, or a button that was already out of date
    // What the user showed goes to the agent; a turn taken back is thrown away (0049).
    QJsonObject recording = stopRecording();
    if (!toAgent)
        recording = QJsonObject();
    if (m_discarded)
        recording = QJsonObject{ { QStringLiteral("discarded"), true } };
    m_turn = toAgent ? QStringLiteral("agent") : QStringLiteral("user");
    m_tookBack = !toAgent;
    if (toAgent) {
        m_message = QStringLiteral("Your turn ended; the agent is working.");
        // The press activated the window, as a person's click does; make sure, so focus
        // behaves as in real use while the agent works. Not when the user has gone to
        // another application since: a press handled late doesn't take their keyboard
        // (design 0171). Nor when the window is active already: a real click has done it,
        // and a press queued while the application was frozen comes before the focus
        // change that followed it, so the window still counts as active.
        if (m_window && !m_window->isActive() && activationAllowed())
            m_window->requestActivate();
    } else {
        m_message = QStringLiteral("You took control back.");
    }
    m_time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    buttonsChanged();
    updateHeldTools();
    Q_EMIT changed();
    Q_EMIT handedOver(m_turn, reply, recording);
}

QString HandoverState::heading() const
{
    switch (m_bug) {
    case Bug::Recording:
        return QStringLiteral("Recording a bug");
    case Bug::Saved:
        return QStringLiteral("Bug recording saved");
    case Bug::Failed:
        return QStringLiteral("The recording couldn't be saved");
    case Bug::Discarded:
        return QStringLiteral("Bug recording discarded");
    case Bug::None:
        break;
    }
    // Whose turn it is, recorded or not: the red light and the line under the message say
    // that it records (rough edges, 2027-01-01).
    if (m_turn == QLatin1StringView("agent"))
        return QStringLiteral("Agent working");
    if (m_turn == QLatin1StringView("question"))
        return QStringLiteral("Question for you");
    return QStringLiteral("Your turn");
}

QString HandoverState::recordingNote() const
{
    if (m_bug == Bug::Recording) {
        return QStringLiteral("Your clicks, keys and typing are recorded. Passwords aren't. "
                              "Nothing is sent anywhere.");
    }
    if (m_recording) {
        return QStringLiteral(
                "Your clicks, keys and typing are recorded for the agent. Passwords aren't.");
    }
    return { };
}

QString HandoverState::replyPrompt() const
{
    if (m_bug == Bug::Recording)
        return QStringLiteral("What went wrong?");
    if (bugMode())
        return { };
    return userHasControl() ? QStringLiteral("Reply (optional)") : QString();
}

QString HandoverState::primaryText() const
{
    if (m_bug == Bug::Recording)
        return QStringLiteral("Stop and save");
    if (bugMode())
        return QStringLiteral("Close");
    // While the agent works, "Take back" is in the heading row instead, away from where
    // the user just pressed (design 0084).
    return userHasControl() ? QStringLiteral("Hand to agent") : QString();
}

QString HandoverState::takeBackText() const
{
    return bugMode() || userHasControl() ? QString() : QStringLiteral("Take back");
}

QString HandoverState::secondaryText() const
{
    if (m_bug == Bug::Recording)
        return QStringLiteral("Discard");
    if (m_bug == Bug::Saved && !m_bugFolder.isEmpty())
        return QStringLiteral("Show the folder");
    if (bugMode())
        return { };
    return m_recording ? QStringLiteral("Hand back without it") : QString();
}

void HandoverState::primary(const QString &reply)
{
    if (pressTooSoon())
        return;
    if (m_bug == Bug::Recording) {
        Q_EMIT bugAction(QStringLiteral("save"), reply);
        return;
    }
    if (bugMode()) {
        Q_EMIT bugAction(QStringLiteral("close"), reply);
        return;
    }
    handTo(userHasControl() ? QStringLiteral("agent") : QStringLiteral("user"), reply);
}

void HandoverState::secondary(const QString &reply)
{
    if (pressTooSoon())
        return;
    if (m_bug == Bug::Recording) {
        Q_EMIT bugAction(QStringLiteral("discard"), reply);
        return;
    }
    if (m_bug == Bug::Saved) {
        Q_EMIT bugAction(QStringLiteral("showFolder"), reply);
        return;
    }
    if (!bugMode())
        handToWithoutRecording(reply);
}

void HandoverState::takeBack()
{
    if (pressTooSoon() || takeBackText().isEmpty())
        return;
    handTo(QStringLiteral("user"), QString());
}

namespace {

/// @brief See HandoverState::setPressGuard().
std::chrono::milliseconds &pressGuard()
{
    static std::chrono::milliseconds guard{ 500 };
    return guard;
}

} // namespace

void HandoverState::setPressGuard(std::chrono::milliseconds guard)
{
    pressGuard() = guard;
}

void HandoverState::buttonsChanged()
{
    m_buttonsChanged.start();
}

bool HandoverState::pressTooSoon() const
{
    return m_buttonsChanged.isValid() && m_buttonsChanged.elapsed() < pressGuard().count();
}

void HandoverState::startBug()
{
    m_bug = Bug::Recording;
    m_bugFolder.clear();
    m_turn = QStringLiteral("user");
    m_message.clear();
    m_time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    m_folded = false;
    buttonsChanged();
    updateHeldTools();
    Q_EMIT changed();
}

void HandoverState::endBug(bool saved, const QString &result, const QString &folder)
{
    if (saved) {
        m_bug = Bug::Saved;
    } else {
        m_bug = result.isEmpty() ? Bug::Discarded : Bug::Failed;
    }
    m_bugFolder = folder;
    m_turn = QStringLiteral("agent");
    m_message = result;
    m_time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    m_folded = false;
    buttonsChanged();
    updateHeldTools();
    Q_EMIT changed();
}

QWindow *HandoverState::window() const
{
    return m_panel ? m_window.data() : nullptr;
}

QObject *HandoverState::panel() const
{
    return m_panel;
}

QString HandoverState::showIn(QWindow *window)
{
    if (m_panel && m_window == window)
        return { };
    const auto panel = Gui::createHandoverPanel(window, this);
    if (!panel)
        return panel.error().message;
    if (m_panel) {
        disconnect(m_panel, nullptr, this, nullptr);
        delete m_panel;
    }
    m_panel = *panel;
    m_window = window;
    // A panel that goes with its window gives control back to the agent. No changed():
    // the panel is half destroyed when this runs, and nothing else shows the state. If it
    // was the user's turn, the handover event says so, with what they showed until then,
    // so an agent waiting for it is woken (design 0092).
    connect(m_panel, &QObject::destroyed, this, [this] {
        const bool wasUsers = userHasControl();
        QJsonObject recording = stopRecording();
        m_turn = QStringLiteral("agent");
        updateHeldTools();
        if (std::exchange(m_bug, Bug::None) == Bug::Recording)
            Q_EMIT bugAction(QStringLiteral("discard"), QString());
        if (wasUsers) {
            recording.insert(QStringLiteral("windowClosed"), true);
            Q_EMIT handedOver(m_turn, QString(), recording);
        }
    });
    return { };
}

HandoverState::~HandoverState()
{
    if (m_panel) {
        disconnect(m_panel, nullptr, this, nullptr);
        delete m_panel;
    }
}

void HandoverState::close()
{
    stopRecording();
    m_bug = Bug::None;
    m_bugFolder.clear();
    if (m_panel) {
        disconnect(m_panel, nullptr, this, nullptr);
        delete m_panel;
    }
    m_turn = QStringLiteral("agent");
    m_message.clear();
    updateHeldTools();
    Q_EMIT changed();
}

bool HandoverState::covers(QWindow *window, const QPointF &pos)
{
    return std::any_of(states().cbegin(), states().cend(), [window, pos](const auto &state) {
        if (!state || !state->m_panel || state->m_window != window)
            return false;
        const auto where = Gui::objectGeometry(state->m_panel);
        return where && where->window == window && where->rect.contains(pos);
    });
}

void HandoverState::updateHeldTools()
{
    // Say how the user came to have control, and when: an agent that didn't hand it over
    // otherwise can't tell why its tools are refused.
    QString how = QStringLiteral("you handed it to them at %1 with app_handover");
    if (m_bug == Bug::Recording) {
        how = QStringLiteral("they started recording a bug at %1");
    } else if (m_tookBack) {
        how = QStringLiteral("they took it back at %1 with the hand-over panel's button");
    }
    ServerPrivate::get(m_server)->holdTools(
            userHasControl() && m_panel ? actingTools() : QSet<QString>(),
            QStringLiteral("The user has control: %1. Tools that act on the application are "
                           "refused until they hand it back. Wait for your turn: event_wait "
                           "{\"sources\": [\"handover\"]}.")
                    .arg(how.arg(m_time)));
}

namespace {

/// @brief Most steps of a recorded turn the event carries (design 0049).
constexpr qsizetype kMaxShownSteps = 200;

/// @brief Adds a recorded turn's steps to @p data, at most kMaxShownSteps.
/// @return What the event's message adds: the steps, one call per line.
QString showedSteps(const QJsonObject &recording, QJsonObject &data)
{
    const QJsonArray all = recording.value(QStringLiteral("steps")).toArray();
    QJsonArray steps;
    QStringList lines;
    for (qsizetype i = 0; i < qMin(all.size(), kMaxShownSteps); ++i) {
        QJsonObject step = all.at(i).toObject();
        // The recorder's own name for a click on a cell, which no tool has: the calls that
        // make it, in the data too.
        const bool cell = step.value(QStringLiteral("call")) == QLatin1StringView("cell_click");
        if (cell) {
            step.insert(QStringLiteral("script"),
                        Detail::cellClickLine(step.value(QStringLiteral("args")).toObject()));
        }
        steps.append(step);
        if (const qint64 paused = step.value(QStringLiteral("pauseMs")).toInteger(); paused > 0) {
            lines << QStringLiteral("  // paused %1 s")
                             .arg(static_cast<double>(paused) / 1000.0, 0, 'f', 1);
        }
        if (cell) {
            lines << QStringLiteral("  ") + step.value(QStringLiteral("script")).toString();
            continue;
        }
        lines << QStringLiteral("  %1(%2)")
                         .arg(step.value(QStringLiteral("call")).toString(),
                              QString::fromUtf8(
                                      QJsonDocument(step.value(QStringLiteral("args")).toObject())
                                              .toJson(QJsonDocument::Compact)));
    }
    data.insert(QStringLiteral("steps"), steps);
    data.insert(QStringLiteral("loggedAfterLastStep"),
                recording.value(QStringLiteral("loggedAfterLastStep")));
    QString text = all.isEmpty()
            ? QStringLiteral(", and showed you nothing: no steps were recorded.")
            : QStringLiteral(", and showed you %1 step(s):\n%2")
                      .arg(all.size())
                      .arg(lines.join(QLatin1Char('\n')));
    if (all.size() > kMaxShownSteps) {
        data.insert(QStringLiteral("stepsLeftOut"), all.size() - kMaxShownSteps);
        text += QStringLiteral("\n  (%1 later step(s) left out)").arg(all.size() - kMaxShownSteps);
    }
    return text;
}

/// @brief The state of @p server, created on first use.
HandoverState *stateOf(Server *server)
{
    auto *state = server->findChild<HandoverState *>(Qt::FindDirectChildrenOnly);
    if (state)
        return state;
    state = new HandoverState(server);
    QObject::connect(
            state, &HandoverState::handedOver, server,
            [server](const QString &to, const QString &reply, const QJsonObject &recording) {
                EventSource *source = handoverSource(*server);
                if (!source)
                    return;
                const bool toAgent = to == QLatin1StringView("agent");
                const bool closed = recording.value(QStringLiteral("windowClosed")).toBool();
                QString message = toAgent ? QStringLiteral("The user handed control to the agent")
                                          : QStringLiteral("The user took control back");
                if (closed) {
                    message = QStringLiteral("The hand-over panel's window closed, so control "
                                             "went back to the agent");
                }
                if (!reply.isEmpty())
                    message += QStringLiteral(": \"%1\"").arg(reply);
                QJsonObject data{ { QStringLiteral("to"), to },
                                  { QStringLiteral("reply"), reply } };
                if (closed)
                    data.insert(QStringLiteral("windowClosed"), true);
                if (recording.contains(QStringLiteral("steps")))
                    message += showedSteps(recording, data);
                if (recording.value(QStringLiteral("discarded")).toBool()) {
                    message += QStringLiteral(
                            ", and chose not to share what they did; it wasn't kept");
                    data.insert(QStringLiteral("discarded"), true);
                }
                source->emitEvent(LogLevel::Notice, message, { }, data);
            });
    return state;
}

} // namespace

HandoverState *HandoverState::of(Server *server)
{
    return stateOf(server);
}

namespace {

/// @brief The app_handover tool.
ToolResult handover(Server *server, const QJsonObject &args)
{
    HandoverState *state = stateOf(server);
    const QString to = args.value(QStringLiteral("to")).toString();
    if (state->bugMode() && state->recording()) {
        return ToolResult::error(QStringLiteral(
                "A bug is being recorded with the panel (\"Record a bug\"); wait until the user "
                "saves or discards it."));
    }
    if (to == QLatin1StringView("close")) {
        if (state->userHasControl() && state->panel()) {
            return ToolResult::error(QStringLiteral(
                    "The user has control; wait for your turn before closing the panel."));
        }
        state->close();
        return ToolResult::text(QStringLiteral("The hand-over panel is closed."));
    }
    if (to == QLatin1StringView("agent") && state->userHasControl() && state->panel()) {
        return ToolResult::error(QStringLiteral(
                "The user has control; only they can hand it back, with the panel's button. "
                "Wait: event_wait {\"sources\": [\"handover\"]}."));
    }
    QWindow *window = state->window();
    if (!window || args.contains(QStringLiteral("window"))) {
        const auto found = Gui::findWindow(args.value(QStringLiteral("window")).toString());
        if (!found)
            return ToolResult::error(found.error().message);
        window = *found;
    }
    const bool show = to == QLatin1StringView("show");
    if (const QString why = state->showIn(window); !why.isEmpty())
        return ToolResult::error(why);
    if (show) {
        if (const QString why = state->startRecording(); !why.isEmpty())
            return ToolResult::error(why);
    }
    const bool question = to == QLatin1StringView("question");
    state->setByAgent(question || show ? QStringLiteral("user") : to,
                      args.value(QStringLiteral("message")).toString(), question);
    if (show) {
        return ToolResult::text(
                QStringLiteral("The user has control, and what they do is recorded; the panel "
                               "in %1 says so. Wait: event_wait {\"sources\": [\"handover\"], "
                               "\"timeoutMs\": 600000}; the event has the steps they showed "
                               "you, as tool calls.")
                        .arg(Gui::describeWindow(window)));
    }
    if (to != QLatin1StringView("agent")) {
        return ToolResult::text(
                QStringLiteral("The user has control; the panel in %1 shows your message. Tools "
                               "that act are refused until they hand it back. Wait: event_wait "
                               "{\"sources\": [\"handover\"], \"timeoutMs\": 600000}; the "
                               "event has their reply.")
                        .arg(Gui::describeWindow(window)));
    }
    return ToolResult::text(
            QStringLiteral("You have control; the panel in %1 tells the user you are working. "
                           "The user can take control back with its button.")
                    .arg(Gui::describeWindow(window)));
}

/// @brief The schema of the events' data, as stateOf()'s handler and showedSteps() make it.
QJsonObject handoverDataSchema()
{
    using Schema::property;
    const QJsonObject step = Detail::closedObject(
            { { QStringLiteral("call"),
                property(JsonType::String,
                         QStringLiteral("The tool; or cell_click, which isn't one: see "
                                        "script.")) },
              { QStringLiteral("args"),
                property(JsonType::Object, QStringLiteral("Its arguments.")) },
              { QStringLiteral("script"),
                property(JsonType::String,
                         QStringLiteral("For cell_click: the tool calls that find the cell and "
                                        "click it.")) },
              { QStringLiteral("note"),
                property(JsonType::String, QStringLiteral("Why the step may be fragile.")) },
              { QStringLiteral("pauseMs"),
                property(JsonType::Integer, QStringLiteral("The user paused this long first.")) },
              { QStringLiteral("waitFor"),
                property(JsonType::String,
                         QStringLiteral("An object that appeared since: wait for it first.")) },
              { QStringLiteral("secret"),
                property(JsonType::Integer,
                         QStringLiteral("Typed into a password field (its number); the text "
                                        "isn't kept.")) } },
            { QStringLiteral("call"), QStringLiteral("args") });
    return Detail::closedObject(
            { { QStringLiteral("to"),
                Schema::enumProperty({ QStringLiteral("agent"), QStringLiteral("user") },
                                     QStringLiteral("Who has control now.")) },
              { QStringLiteral("reply"),
                property(JsonType::String,
                         QStringLiteral("What the user typed in the panel; may be empty.")) },
              { QStringLiteral("steps"),
                Schema::arrayProperty(step,
                                      QStringLiteral("After app_handover 'show': what the user "
                                                     "did, as tool calls; at most 200.")) },
              { QStringLiteral("stepsLeftOut"),
                property(JsonType::Integer, QStringLiteral("Later steps left out.")) },
              { QStringLiteral("loggedAfterLastStep"),
                Schema::arrayProperty(property(JsonType::String, { }),
                                      QStringLiteral("The application's log lines after the "
                                                     "last step.")) },
              { QStringLiteral("discarded"),
                property(JsonType::Boolean,
                         QStringLiteral("True: the user chose not to share what they did.")) },
              { QStringLiteral("windowClosed"),
                property(JsonType::Boolean,
                         QStringLiteral("True: the panel's window closed during the user's "
                                        "turn.")) } },
            { QStringLiteral("to"), QStringLiteral("reply") });
}

} // namespace

void installHandoverTool(Server &server)
{
    if (!handoverSource(server)) {
        auto *source =
                new EventSource(QStringLiteral("handover"),
                                QStringLiteral("the user passing control (app_handover)"), &server);
        Detail::setEventDataSchema(source, handoverDataSchema());
        server.addEventSource(source);
    }
    ToolDefinition def;
    def.name = QStringLiteral("app_handover");
    def.title = QStringLiteral("Take turns");
    def.description = QStringLiteral(
            "Hand the user control with a message in a panel ('show': record their turn), or "
            "say what you are doing. Wait on 'handover' events.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("to"),
                      Schema::enumProperty({ QStringLiteral("user"), QStringLiteral("question"),
                                             QStringLiteral("show"), QStringLiteral("agent"),
                                             QStringLiteral("close") },
                                           QStringLiteral("Who has control.")) },
                    { QStringLiteral("message"),
                      Schema::property(JsonType::String, QStringLiteral("Shown.")) },
                    { QStringLiteral("window"),
                      Schema::property(JsonType::String, QStringLiteral("Window.")) },
            },
            { QStringLiteral("to") });
    Server *s = &server;
    server.addTool(def, [s](const QJsonObject &args) { return handover(s, args); });
}

} // namespace Sonde
