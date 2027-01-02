# Design documents

Why Sonde is designed the way it is. Each document has a permanent number, a
status, and links to the documents it updates, or that update it. Once
implemented, it also records what changed while it was being implemented.
[0001](0001-design-documents.md) explains how they work, and when to write
one.

The [guides](../README.md) describe how things work *now*. These
documents explain *why*, and keep the alternatives and the history. Before
changing a design, read its document, and write a new one that updates or
supersedes it.

| No. | Title | Status | Implemented |
|-----|-------|--------|----------------|
| [0001](0001-design-documents.md) | Design documents | Active | |
| [0002](0002-core-server.md) | The core server | Implemented | 2026-11-29 |
| [0003](0003-object-tree.md) | The object tree and object specs | Implemented | 2026-11-29 |
| [0004](0004-gui-integrations-and-input.md) | GUI integrations, screenshots and input | Implemented | 2026-11-29 |
| [0005](0005-events.md) | Events | Implemented | 2026-11-29 |
| [0006](0006-containers.md) | Applications in containers | Implemented | 2026-11-29 |
| [0007](0007-limits-hardening-fuzzing.md) | Limits, hardened parsing, fuzzing and release builds | Implemented | 2026-11-29 |
| [0008](0008-input-delivery-reports.md) | Input delivery reports | Implemented | 2026-11-29 |
| [0009](0009-signal-watches.md) | Signal watches | Implemented | 2026-11-29 |
| [0010](0010-agent-loop.md) | The agent loop: sonde and bridge --reconnect | Implemented | 2026-11-29 |
| [0011](0011-qml-windows.md) | Windows the agent writes in QML | Implemented | 2026-11-29 |
| [0012](0012-discoverable-actions.md) | Discoverable actions | Implemented | 2026-11-29 |
| [0013](0013-models-state-and-layout.md) | Models, waiting, state diffs, QML evaluation and layout | Implemented | 2026-11-29 |
| [0014](0014-code-style-and-hooks.md) | Code style, git hooks and the development environment | Implemented | 2026-11-29 |
| [0015](0015-threaded-transport.md) | Answering while the main thread is blocked | Implemented (phase 6 moved to 0016) | 2026-11-29 |
| [0016](0016-main-thread-stack-samples.md) | Main-thread stack samples | Accepted (phase 1 implemented, released in 1.1.0; phase 2 to do) | |
| [0017](0017-overflow-search.md) | Finding items that overflow | Implemented | 2026-11-30 |
| [0018](0018-endpoints-per-checkout.md) | An endpoint for each checkout | Implemented | 2026-11-30 |
| [0019](0019-avoiding-port-clashes.md) | Avoiding port clashes between checkouts | Implemented | 2026-11-30 |
| [0020](0020-scrolling-views-and-popup-windows.md) | Waiting for scrolling views, and popups outside screenshots | Implemented | 2026-11-30 |
| [0021](0021-signal-traces.md) | Signal traces | Implemented | 2026-11-30 |
| [0022](0022-qml-binding-inspection.md) | Inspecting QML bindings | Implemented (steps 1 and 2a; 2b and 3 deferred) | 2026-11-30 |
| [0023](0023-qml-template-library.md) | A library of QML windows, and trusting it | Implemented | 2026-11-30 |
| [0024](0024-continuous-integration.md) | Continuous integration | Implemented | 2026-11-30 |
| [0025](0025-installing-as-a-package.md) | Installing Sonde as a package | Implemented | 2026-12-01 |
| [0026](0026-renaming-to-sonde.md) | Renaming QtMcp to Sonde | Implemented | 2026-12-01 |
| [0027](0027-tool-names-and-token-cost.md) | Tool names, and what the tool list costs | Implemented | 2026-12-01 |
| [0028](0028-one-command-and-one-directory.md) | One command, and one project directory | Implemented | 2026-12-01 |
| [0029](0029-randomised-tests.md) | Randomised tests, in disposable containers | Implemented (ThreadSanitizer is by hand only) | 2026-12-01 |
| [0030](0030-sonde-command-in-cpp.md) | The `sonde` command in C++ | Implemented | 2026-12-01 |
| [0031](0031-public-api-for-1-0.md) | The public API, for 1.0 | Implemented (released in 0.9.0 and 1.0.0) | 2026-12-01 |
| [0032](0032-threadsanitizer-in-ci.md) | ThreadSanitizer in CI, against a Qt built with it | Implemented | 2026-12-01 |
| [0033](0033-approving-clients.md) | Approving clients, and a release-build example | Implemented (released in 0.9.0) | 2026-12-01 |
| [0034](0034-instruments.md) | Instruments that come with Sonde | Implemented (released in 1.1.0) | 2026-12-02 |
| [0035](0035-repro-scripts.md) | Repro scripts: running and recording | Implemented (phase 1 released in 1.2.0, phase 2 in 1.3.0) | 2026-12-02 |
| [0036](0036-man-pages-and-completions.md) | Man pages and shell completions | Implemented (released in 1.1.0) | 2026-12-02 |
| [0037](0037-reading-big-applications.md) | Reading and targeting in big applications | Implemented | 2026-12-03 |
| [0038](0038-bridge-before-the-application.md) | A bridge started before the application | Implemented | 2026-12-03 |
| [0039](0039-testing-the-tool-list.md) | Testing how well the tool list works | Implemented | 2026-12-03 |
| [0040](0040-what-the-model-sees.md) | What the model sees of a tool's result | Implemented | 2026-12-03 |
| [0041](0041-the-order-of-the-tool-list.md) | The order of the tool list | Implemented | 2026-12-03 |
| [0042](0042-a-focused-set-of-tool-changes.md) | A focused set of tool changes | Implemented | 2026-12-03 |
| [0043](0043-testing-against-the-next-qt.md) | Testing against the next Qt | Implemented | 2026-12-04 |
| [0044](0044-an-arming-that-lasts.md) | An arming that lasts | Implemented | 2026-12-04 |
| [0045](0045-smaller-screenshots-by-default.md) | Smaller screenshots by default | Implemented | 2026-12-04 |
| [0046](0046-feedback-when-asked.md) | Feedback when asked | Implemented | 2026-12-04 |
| [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) | Inactive windows, stall size, and the CLI over a socket | Implemented | 2026-12-04 |
| [0048](0048-handing-control-between-user-and-agent.md) | Handing control between user and agent | Implemented | 2026-12-04 |
| [0049](0049-show-me-recording-the-users-turn.md) | Show me: recording the user's turn | Implemented | 2026-12-04 |
| [0050](0050-the-nearest-ancestor-in-a-spec.md) | The nearest ancestor in a spec | Implemented | 2026-12-04 |
| [0051](0051-a-docker-bridge-that-stays.md) | A docker bridge that stays | Implemented | 2026-12-04 |
| [0052](0052-objects-that-arent-qobjects.md) | Objects that aren't QObjects | Implemented | 2026-12-04 |
| [0053](0053-focus-and-hover.md) | Focus and hover | Implemented | 2026-12-05 |
| [0054](0054-every-feature-in-a-guide.md) | Every feature in a guide | Implemented | 2026-12-05 |
| [0055](0055-recording-a-bug-in-a-qa-build.md) | Recording a bug in a QA build | Implemented | 2026-12-05 |
| [0056](0056-a-website-for-people-and-agents.md) | A website for people and agents | Implemented | 2026-12-05 |
| [0057](0057-a-pipeline-with-worker-threads.md) | A pipeline with worker threads, and a field test on it | Implemented: the application is built and the field test run ([the report](../field-tests/stream-player.md)) | 2026-12-05 |
| [0058](0058-a-call-that-blocks-the-main-thread.md) | A call that blocks the main thread gets an answer | Implemented | 2026-12-05 |
| [0059](0059-objects-on-worker-threads.md) | Objects on worker threads | Implemented | 2026-12-06 |
| [0060](0060-every-tool-on-worker-threads.md) | Every tool against worker threads, and chaos with them | Implemented | 2026-12-06 |
| [0061](0061-stalls-while-they-last-and-every-thread.md) | Stalls while they last, and every thread's stack | Implemented | 2026-12-06 |
| [0062](0062-threads-without-an-event-loop.md) | Threads without an event loop | Implemented | 2026-12-06 |
| [0063](0063-a-stall-on-purpose.md) | A stall on purpose | Implemented | 2026-12-06 |
| [0064](0064-a-guided-tour.md) | A guided tour | Implemented | 2026-12-06 |
| [0065](0065-qml-in-a-qquickwidget.md) | QML in a QQuickWidget | Implemented | 2026-12-06 |
| [0066](0066-clipped-objects-and-points-outside.md) | Clipped objects, and points outside the window | Implemented | 2026-12-06 |
| [0067](0067-where-sonde-saves-images.md) | Where `sonde` saves images | Implemented | 2026-12-06 |
| [0068](0068-sonde-in-code-that-isnt-qt.md) | Sonde in code that isn't Qt, and timing marks | Implemented (phase 1 in 1.12.0, phase 2, the gRPC adapter, in 1.13.0) | 2026-12-07 |
| [0069](0069-trusting-the-endpoint-file.md) | Trusting the endpoint file | Implemented | 2026-12-07 |
| [0070](0070-hover-that-was-delivered.md) | Hover that was delivered | Implemented | 2026-12-07 |
| [0071](0071-windows-for-a-process-without-any.md) | Windows for a process that has none | Implemented (phase 1 in 1.14.0, phase 2 in 1.15.0) | 2026-12-08 |
| [0072](0072-instructions-that-point-to-tools.md) | Instructions that point to tools | Implemented | 2026-12-09 |
| [0073](0073-mcp-without-a-handshake.md) | MCP without a handshake (protocol version 2026-07-28) | Accepted; phases 1 and 2 implemented | |
| [0074](0074-protocol-limits.md) | Limits in the protocol layer | Implemented | 2026-12-08 |
| [0075](0075-the-events-extension.md) | The Events extension | Accepted; phases 1 and 2 implemented | |
| [0076](0076-the-tour-with-an-agent-as-the-user.md) | The tour with an agent as the user | Accepted; phase 1 and phase 2's report implemented | |
| [0077](0077-objects-that-move-to-the-main-thread.md) | Objects that move to the main thread | Implemented | 2026-12-08 |
| [0078](0078-acting-on-an-inactive-window.md) | Acting on an inactive window | Implemented | 2026-12-08 |
| [0079](0079-activating-a-window-inside-qt.md) | Activating a window inside Qt only | Implemented | 2026-12-08 |
| [0080](0080-what-a-stall-was.md) | What a stall was, from its samples | Implemented | 2026-12-09 |
| [0081](0081-tool-profiles.md) | Tool profiles: what a client may do | Implemented | 2026-12-10 |
| [0082](0082-cells-in-values.md) | Cells in values: `QModelIndex` as a cell | Implemented | 2026-12-09 |
| [0083](0083-where-the-events-are-now.md) | Where the events are now: `event_read` with `limit` 0 | Implemented | 2026-12-09 |
| [0084](0084-a-take-back-button-out-of-the-way.md) | A Take back button out of the way | Implemented | 2026-12-09 |
| [0085](0085-folding-qt-and-sonde-frames.md) | Folding Qt's templates and Sonde's own frames | Implemented | 2026-12-09 |
| [0086](0086-traces-in-the-order-signals-began.md) | Traces in the order signals began | Implemented | 2026-12-09 |
| [0087](0087-roles-a-row-repeats.md) | Roles a row repeats in every cell | Implemented | 2026-12-09 |
| [0088](0088-a-skill-for-checking-work.md) | A skill for checking work in the running application | Accepted; phase 1 implemented | |
| [0089](0089-the-conformance-suite.md) | Running MCP's conformance suite | Implemented | 2026-12-09 |
| [0090](0090-a-sampler-that-cant-hang.md) | A stack sampler that can't hang the application | Implemented | 2026-12-10 |
| [0091](0091-ids-that-outlive-their-objects.md) | Ids that outlive their objects | Implemented | 2026-12-10 |
| [0092](0092-tools-that-do-what-they-say.md) | Tools that do what they say | Implemented | 2026-12-10 |
| [0093](0093-unwinding-a-copy-on-linux.md) | Unwinding a copy of the stack on Linux | Implemented | 2026-12-10 |
| [0094](0094-reading-past-a-cut-value.md) | Reading past a cut value | Implemented | 2026-12-10 |
| [0095](0095-qml-inside-its-signal.md) | What QML does, inside the signal that caused it | Implemented (released in 1.15.0) | 2026-12-10 |
| [0096](0096-guidance-that-reaches-the-agent.md) | Guidance that reaches the agent | Implemented (released in 1.16.0) | 2026-12-11 |
| [0097](0097-faster-checks.md) | Faster checks, in the hooks and in CI | Implemented (released in 1.16.0) | 2026-12-12 |
| [0098](0098-checking-through-sonde.md) | Asking the agent to check through Sonde | Implemented (released in 1.16.0) | 2026-12-12 |
| [0099](0099-what-input-did.md) | Saying what an input did | Implemented (released in 1.16.0) | 2026-12-13 |
| [0100](0100-reading-values.md) | Reading values | Implemented (released in 1.16.0) | 2026-12-13 |
| [0101](0101-item-views-without-a-model.md) | Item views without a model | Implemented (released in 1.16.0) | 2026-12-13 |
| [0102](0102-what-the-non-qt-api-lacks.md) | What the API for code that isn't Qt lacks | Implemented | 2026-12-13 |
| [0103](0103-slots-in-signal-traces.md) | The slots each signal ran | Implemented (released in 1.17.0) | 2026-12-13 |
| [0104](0104-adopting-the-project-workflow.md) | Adopting the project workflow | Implemented (released in 1.17.0) | 2026-12-13 |
| [0105](0105-a-name-another-copy-holds.md) | A name another copy holds | Implemented (released in 1.17.0) | 2026-12-13 |
| [0106](0106-fields-that-repeat-the-message.md) | Fields that repeat the message | Implemented (released in 1.17.0) | 2026-12-13 |
| [0107](0107-counting-connections-safely.md) | Counting connections safely | Implemented (released in 1.17.0) | 2026-12-13 |
| [0108](0108-delegates-a-view-let-go.md) | Delegates a view let go | Implemented (released in 1.17.0) | 2026-12-14 |
| [0109](0109-a-project-with-only-a-socket.md) | A project with only a socket | Implemented (released in 1.17.0) | 2026-12-14 |
| [0110](0110-a-calls-log-before-its-reply.md) | A call's log before its reply | Implemented (released in 1.17.0) | 2026-12-14 |
| [0111](0111-resource-templates.md) | Resource templates | Implemented (released in 1.17.0) | 2026-12-14 |
| [0112](0112-resources-from-the-command-line.md) | Resources from the command line | Implemented (released in 1.17.0) | 2026-12-14 |
| [0113](0113-naming-a-member-function-slot.md) | Naming a member-function slot | Implemented (released in 1.17.0) | 2026-12-14 |
| [0114](0114-the-viewers-windows-beside-the-applications.md) | The viewer's windows beside the application's | Implemented (released in 1.17.0) | 2026-12-14 |
| [0115](0115-building-quickjs-ourselves.md) | Building QuickJS from our own target | Implemented (released in 1.17.0) | 2026-12-15 |
| [0116](0116-the-call-a-stall-was-in.md) | The call a stall was in | Implemented (released in 1.17.0) | 2026-12-15 |
| [0117](0117-sonde-in-an-application-that-doesnt-embed-it.md) | Sonde in an application that doesn't embed it | Implemented (released in 1.17.0) | 2026-12-15 |
| [0118](0118-progress-on-the-calls-own-stream.md) | Progress on the call's own stream | Implemented (released in 1.17.0) | 2026-12-15 |
| [0119](0119-names-of-other-threads-objects.md) | Names of other threads' objects | Implemented | 2026-12-16 |
| [0120](0120-registering-the-event-callback-early.md) | Registering the event callback early | Implemented | 2026-12-16 |
| [0121](0121-requests-before-the-application.md) | Requests sent before the application is there | Implemented | 2026-12-16 |
| [0122](0122-guidance-agents-find.md) | Guidance that agents using Sonde find, and how to tell | Implemented | 2026-12-16 |
| [0123](0123-guidance-agents-reach.md) | Guidance that reaches agents using Sonde | Implemented | 2026-12-16 |
| [0124](0124-documentation-agents-developing-sonde-find.md) | Documentation that agents developing Sonde find, and how to tell | Implemented; the index measured and not kept | 2026-12-16 |
| [0125](0125-what-a-signal-is-connected-to.md) | What a signal is connected to | Implemented | 2026-12-17 |
| [0126](0126-naming-the-unseen-slots.md) | Naming the slots a trace didn't see | Implemented | 2026-12-17 |
| [0127](0127-whole-changes-by-agents-changing-sonde.md) | Whole changes by agents changing Sonde, and how to tell | Implemented | 2026-12-17 |
| [0128](0128-the-application-log-without-waiting-on-the-disk.md) | The application's log, without waiting on the disk | Implemented | 2026-12-18 |
| [0129](0129-an-application-stopped-in-a-debugger.md) | An application stopped in a debugger | Implemented | 2026-12-18 |
| [0130](0130-what-an-input-changed.md) | What an input changed | Implemented | 2026-12-18 |
| [0131](0131-what-an-input-logged.md) | What an input logged | Implemented | 2026-12-18 |
| [0132](0132-whose-copy-the-agent-drives.md) | Whose copy the agent drives | Implemented | 2026-12-18 |
| [0133](0133-getters-an-input-reads.md) | The getters an input reads | Implemented | 2026-12-19 |
| [0134](0134-beliefs-at-the-point-of-choice.md) | What an agent believes about a tool when it chooses one | Implemented | 2026-12-20 |
| [0135](0135-stack-samples-a-debugger-lets-through.md) | Stack samples a debugger lets through | Implemented | 2026-12-20 |
| [0136](0136-pointing-to-the-local-socket.md) | Pointing to the local socket | Implemented | 2026-12-20 |
| [0137](0137-what-an-input-compares-in-a-large-window.md) | What an input compares in a large window | Implemented | 2026-12-20 |
| [0138](0138-how-long-an-input-may-compare.md) | How long an input may compare | Implemented | 2026-12-21 |
| [0139](0139-saying-that-the-application-crashed.md) | Saying that the application crashed | Implemented | 2026-12-21 |
| [0140](0140-why-no-drag-started.md) | Saying why no drag started | Implemented | 2026-12-21 |
| [0141](0141-a-drag-from-the-background.md) | A drag from the background | Implemented | 2026-12-21 |
| [0142](0142-when-the-platform-refuses-activation.md) | When the platform refuses to activate a window | Withdrawn | |
| [0143](0143-a-window-whose-dialog-has-the-focus.md) | A window whose dialog has the focus | Implemented | 2026-12-21 |
| [0144](0144-a-drag-into-a-popup.md) | A drag into a popup it opens | Implemented | 2026-12-21 |
| [0145](0145-the-action-that-is-on-screen.md) | The action that is on screen | Implemented | 2026-12-21 |
| [0146](0146-a-drag-that-waits-for-the-mouse.md) | A drag that waits for the mouse | Implemented | 2026-12-22 |
| [0147](0147-unwinding-a-crash-afterwards.md) | Unwinding a crash afterwards | Implemented | 2026-12-22 |
| [0148](0148-statuses-that-stay-true.md) | Design statuses that stay true | Implemented | 2026-12-22 |
| [0149](0149-smaller-stall-replies.md) | Smaller stall replies | Implemented | 2026-12-22 |
| [0150](0150-the-code-behind-an-event.md) | The code behind an event | Implemented | 2026-12-23 |
| [0151](0151-who-closed-that-window.md) | Who closed that window | Implemented | 2026-12-23 |
| [0152](0152-a-stall-in-fewer-frames.md) | A stall in fewer frames, and once | Implemented | 2026-12-24 |
| [0153](0153-the-call-that-crashed-it.md) | The call that crashed it | Implemented | 2026-12-24 |
| [0154](0154-which-action-a-shortcut-triggers.md) | Which action a shortcut triggers | Implemented | 2026-12-25 |
| [0155](0155-a-crash-while-it-starts.md) | A crash while the application starts | Implemented | 2026-12-26 |
| [0156](0156-app-info-without-a-gui.md) | app_info without a GUI | Implemented | 2026-12-27 |
| [0157](0157-a-macos-result-from-the-maintainers-mac.md) | A macOS result from the maintainer's Mac | Implemented | 2026-12-27 |
| [0158](0158-input-for-an-application-without-qt-gui.md) | Input for an application without Qt GUI | Implemented | 2026-12-27 |
| [0159](0159-several-applications-in-a-project.md) | Several applications in a project | Implemented | 2026-12-27 |
| [0160](0160-a-port-method-that-returns-values.md) | A port method that returns values | Implemented | 2026-12-27 |
| [0161](0161-a-compact-model-read.md) | A compact model_read | Implemented | 2026-12-27 |
| [0162](0162-a-shorter-wait-from-commit-to-green.md) | A shorter wait from commit to green | Implemented | 2026-12-27 |
| [0163](0163-keys-held-down.md) | Keys held down | Implemented | 2026-12-27 |
| [0164](0164-arguments-by-name.md) | Arguments by name | Implemented | 2026-12-27 |
| [0165](0165-a-stand-ins-own-values.md) | A stand-in's own values | Implemented | 2026-12-27 |
| [0166](0166-marks-lost-and-marks-overwritten.md) | Marks lost and marks overwritten | Implemented | 2026-12-27 |
| [0167](0167-the-endpoint-options-after-every-command.md) | The endpoint options after every command | Implemented | 2026-12-28 |
| [0168](0168-a-surface-input-that-threw-fails-its-call.md) | A surface input that threw fails its call | Implemented | 2026-12-28 |
| [0169](0169-a-surface-for-screenshots-only.md) | A surface for screenshots only | Implemented | 2026-12-28 |
| [0170](0170-the-running-application-by-default.md) | The running application by default | Implemented | 2026-12-28 |
| [0171](0171-the-hand-over-panel-and-the-keyboard.md) | The hand-over panel and the keyboard | Implemented | 2026-12-28 |
| [0172](0172-an-ongoing-stall-decided-when-sampled.md) | An ongoing stall, decided when it is sampled | Implemented | 2026-12-28 |
| [0173](0173-threads-that-block-the-signal.md) | Threads that block the signal | Implemented | 2026-12-29 |
| [0174](0174-a-port-request-that-takes-its-time.md) | A port request that takes its time | Implemented | 2026-12-29 |
| [0175](0175-arguments-for-sonde-start.md) | Arguments for `sonde start` | Implemented | 2026-12-29 |
| [0176](0176-gamepad-input-for-a-surface.md) | Gamepad input for a surface | Implemented | 2026-12-30 |
| [0177](0177-a-port-methods-overloads.md) | A port method's overloads | Implemented | 2026-12-31 |
| [0178](0178-how-long-a-call-took.md) | How long a call took | Implemented | 2026-12-31 |
| [0179](0179-a-wait-as-easy-as-sleep.md) | A wait as easy as sleep | Implemented | 2026-12-31 |
| [0180](0180-a-methods-value-as-data.md) | A method's value as data | Implemented | 2026-12-31 |
| [0181](0181-what-an-object-is-for.md) | What an object is for | Implemented | 2026-12-31 |
| [0182](0182-a-screenshot-of-a-region.md) | A screenshot of a region | Implemented | 2026-12-31 |
| [0183](0183-recording-a-surface.md) | Recording a surface | Implemented | 2026-12-31 |
| [0184](0184-holds-and-sticks-in-a-recording.md) | Holds and sticks in a recording | Implemented | 2026-12-31 |
| [0185](0185-mouse-buttons-held-down.md) | Mouse buttons held down | Implemented | 2026-12-31 |
| [0186](0186-taking-control-without-qt-gui.md) | Taking control without Qt GUI | Implemented | 2027-01-01 |
| [0187](0187-which-port-values-can-be-set.md) | Which port values can be set | Implemented | 2027-01-01 |
| [0188](0188-sonde-marks-takes-an-apps-name.md) | sonde marks takes an app's name | Implemented | 2027-01-01 |
| [0189](0189-a-stall-in-the-reply-of-the-input-that-caused-it.md) | A stall in the reply of the input that caused it | Implemented | 2027-01-01 |
| [0190](0190-a-stall-soon-after-another-is-sampled.md) | A stall soon after another is sampled | Implemented | 2027-01-01 |
| [0191](0191-a-local-name-too-long-for-some-checkouts.md) | A local name too long for some checkouts | Implemented | 2027-01-01 |
| [0192](0192-what-a-ports-values-and-methods-can-say.md) | What a port's values and methods can say | Implemented | 2027-01-01 |
| [0193](0193-a-modal-window-app-info-doesnt-mention.md) | A modal window app_info doesn't mention | Implemented | 2027-01-01 |
| [0194](0194-an-objects-event-filters.md) | An object's event filters | Implemented | 2027-01-01 |
| [0195](0195-reading-a-long-return-value.md) | Reading a long return value | Implemented | 2027-01-01 |
| [0196](0196-an-events-whole-stack.md) | An event's whole stack | Implemented | 2027-01-01 |
| [0197](0197-naming-the-application-on-the-default-port.md) | Naming the application on the default port | Implemented | 2027-01-01 |
| [0198](0198-app-handover-before-the-turns-are-set-up.md) | app_handover before the turns are set up | Implemented | 2027-01-01 |
| [0199](0199-geometry-out-of-an-inputs-changes.md) | Geometry out of an input's changes | Implemented | 2027-01-01 |
| [0200](0200-the-other-threads-of-a-stall-in-fewer-bytes.md) | The other threads of a stall in fewer bytes | Implemented | 2027-01-02 |
| [0201](0201-signals-of-a-port-object.md) | Signals of a port object | Accepted | |

"Implemented" is the date of the main commit; each document's header names
its commits by subject, and its implementation notes list the later fixes. Documents 0002 to 0014 were written after the fact (see 0001).

To add one: take the next number, copy the header and sections described in
[0001](0001-design-documents.md), add a row here, and add the reverse links
to the documents yours updates or supersedes.
