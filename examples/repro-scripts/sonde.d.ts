// Declarations for `sonde run` scripts (design 0035), written by `sonde types` from the
// application's tools. Keep this file next to the scripts, with a jsconfig.json, and an
// editor with a TypeScript service completes and checks them (add // @ts-check at the top).

/** What a tool returns: its structured result, its text, and the files its images were saved to. */
interface SondeResult {
    /** What the tool says beyond its data: a hint, a note or a summary (design 0040). */
    $message?: string;
    /** The text the tool answered with: for a tool with structured data, that data as JSON. */
    text: string;
    /** The files its images were saved to (sonde-N.png, in .sonde/state/images/ in a project). */
    images: string[];
    /** For a tool that checks or waits: whether the condition was met. */
    met?: boolean;
    [key: string]: unknown;
}

/** A tool refused, or the application couldn't be reached. Uncaught, it ends the script with exit status 1. */
declare class ToolError extends Error {
    /** The tool's result, if it answered. */
    result?: SondeResult;
}

/**
 * Fails the script, with exit status 4, if `value` is a result whose `met` is false, or is
 * otherwise false. Returns `value`.
 */
declare function check<T>(value: T, message?: string): T;

/** Prints a line on standard error; values that aren't strings as JSON. */
declare function log(...values: unknown[]): void;

/** Waits `ms` milliseconds. Prefer state_wait and event_wait, which wait only as long as needed. */
declare function sleep(ms: number): void;

/** The script's own arguments: what follows its file name in `sonde run SCRIPT ARG...`. */
declare const args: string[];

/** Builds and starts the application, as `sonde start` does, and waits until it is ready. A failed build ends the script with exit status 2. The application is stopped when the script ends. `args` go to the application after "run"'s, as `sonde start -- ARGS` gives them; `build: false` starts it without building, as `--no-build` does. */
declare function start(options?: { args?: string[]; build?: boolean }): void;

/** The same as start(). */
declare function restart(options?: { args?: string[]; build?: boolean }): void;

/** Stops the application, as `sonde stop` does. */
declare function stop(): void;

interface WindowListArgs {
    /** Include hidden windows. */
    includeHidden?: boolean;
}
/** Top-level windows: id, class, title, type, geometry, visibility and focus. */
declare function window_list(args?: WindowListArgs): SondeResult;

interface WindowScreenshotArgs {
    /** Image format. */
    format?: "png" | "jpeg";
    height?: number;
    /** Px around object or region. */
    margin?: number;
    /** Longest edge. */
    maxSize?: number;
    /** Object spec to crop to. */
    object?: string;
    /** JPEG quality 1-100. */
    quality?: number;
    width?: number;
    /** Window. */
    window?: string;
    x?: number;
    y?: number;
}
/** Capture a window, or an object or region (x, y, width, height) of it, as an image. */
declare function window_screenshot(args?: WindowScreenshotArgs): SondeResult;

interface ObjectTreeArgs {
    /** Only this class or its subclasses, e.g. 'QAction', or a QML type, e.g. 'ControlPanel'. */
    className?: string;
    /** Most levels. */
    depth?: number;
    /** Most lines. */
    maxNodes?: number;
    /** Where to start. */
    root?: string;
    /** Skip hidden objects and what is below them. */
    visibleOnly?: boolean;
}
/** The QObject tree as indented lines '@id Class#objectName text="..."', from the windows and the application object, or root. */
declare function object_tree(args?: ObjectTreeArgs): SondeResult;

interface ObjectInspectArgs {
    /** Each signal's connections. */
    connections?: boolean;
    /** Only names containing this, any case. */
    filter?: string;
    /** Where the part starts. */
    from?: number;
    /** Include signals, slots and invokables. */
    methods?: boolean;
    /** Object spec. */
    object: string;
    /** Only these. */
    properties?: string[];
    /** One value, a part at a time: a name or path (items/3/name). */
    property?: string;
}
/** An object's classes, properties with values, signals, slots and invokables. */
declare function object_inspect(args: ObjectInspectArgs): SondeResult;

interface ObjectAtArgs {
    /** Window. */
    window?: string;
    /** X in window coordinates. */
    x: number;
    /** Y in window coordinates. */
    y: number;
}
/** The deepest widget or Qt Quick item at a window coordinate, with its ancestors. */
declare function object_at(args: ObjectAtArgs): SondeResult;

interface InputClickArgs {
    /** Mouse button. */
    button?: "left" | "right" | "middle" | "back" | "forward";
    /** 2 double, 3 triple-click. */
    count?: number;
    hold?: boolean;
    /** Modifier keys held during it. */
    modifiers?: ("shift" | "ctrl" | "alt" | "meta")[];
    /** Object spec. */
    object?: string;
    /** Without a point, where it is. */
    release?: boolean;
    /** Settle time in ms. */
    settleMs?: number;
    /** Window. */
    window?: string;
    /** X in 'object' or window. */
    x?: number;
    /** Y in 'object' or window. */
    y?: number;
}
/** Click at a window coordinate or an object, or hold or release a button. */
declare function input_click(args?: InputClickArgs): SondeResult;

interface InputTextArgs {
    /** Object spec to focus first. */
    object?: string;
    /** Settle time in ms. */
    settleMs?: number;
    /** Text to type. */
    text: string;
    /** Window. */
    window?: string;
}
/** Type text into the focused object as key events ('\n' presses Return, '\t' Tab). */
declare function input_text(args: InputTextArgs): SondeResult;

interface InputKeysArgs {
    /** Only say what it would trigger. */
    dryRun?: boolean;
    /** Keep them down. */
    hold?: boolean;
    /** Key sequence. */
    keys?: string;
    /** Object spec to focus first. */
    object?: string;
    /** Let go; no keys: all. */
    release?: boolean;
    /** Times to press. */
    repeat?: number;
    /** Settle time in ms. */
    settleMs?: number;
    /** Window. */
    window?: string;
}
/** Press keys: 'Return', 'Ctrl+S', 'W+D', or a sequence: 'Ctrl+K, Ctrl+C'. Fires shortcuts. */
declare function input_keys(args?: InputKeysArgs): SondeResult;

interface InputScrollArgs {
    /** Notches; positive scrolls right. */
    deltaX?: number;
    /** Notches; positive scrolls down. */
    deltaY?: number;
    /** Modifier keys held during it. */
    modifiers?: ("shift" | "ctrl" | "alt" | "meta")[];
    /** Object spec. */
    object?: string;
    /** Settle time in ms. */
    settleMs?: number;
    /** Window. */
    window?: string;
    /** X in 'object' or window. */
    x?: number;
    /** Y in 'object' or window. */
    y?: number;
}
/** Turn the mouse wheel over a window coordinate or an object: a Qt event with the modifiers set, not through the platform. */
declare function input_scroll(args?: InputScrollArgs): SondeResult;

interface InputDragArgs {
    /** Button. */
    button?: "left" | "right" | "middle";
    /** Modifier keys held during it. */
    modifiers?: ("shift" | "ctrl" | "alt" | "meta")[];
    /** Object spec. */
    object?: string;
    /** Settle time in ms. */
    settleMs?: number;
    /** Moves per leg. */
    steps?: number;
    /** End spec. */
    toObject?: string;
    /** End X in 'toObject' or window. */
    toX?: number;
    /** End Y, likewise. */
    toY?: number;
    /** Up to 10 points on the way: {object} or {x, y}, holdMs to stay; after one, also in a menu it opens. */
    via?: unknown[];
    /** Window. */
    window?: string;
    /** X in 'object' or window. */
    x?: number;
    /** Y in 'object' or window. */
    y?: number;
}
/** Press, move, release: sliders, splitters, selections. A QDrag the application starts is dropped at the end, except on Windows and macOS. */
declare function input_drag(args?: InputDragArgs): SondeResult;

interface InputMoveArgs {
    /** Modifier keys held during it. */
    modifiers?: ("shift" | "ctrl" | "alt" | "meta")[];
    /** Object spec. */
    object?: string;
    /** Settle time in ms. */
    settleMs?: number;
    /** Window. */
    window?: string;
    /** X in 'object' or window. */
    x?: number;
    /** Y in 'object' or window. */
    y?: number;
}
/** Move the pointer (hover) to a window coordinate or an object. */
declare function input_move(args?: InputMoveArgs): SondeResult;

interface StateWaitArgs {
    /** Until it contains this. */
    contains?: unknown;
    /** Until it equals this JSON value. */
    equals?: unknown;
    /** Until an object matches this spec. */
    exists?: string;
    /** Until none matches this spec. */
    gone?: string;
    /** Until it differs from this. */
    notEquals?: unknown;
    /** Object spec. */
    object?: string;
    /** Property name, e.g. 'enabled'. */
    property?: string;
    /** Quiet ms, for still. */
    settleMs?: number;
    /** Until input settles. */
    still?: boolean;
    /** Longest wait. */
    timeoutMs?: number;
}
/** Wait until a condition holds, instead of sleeping: a property has a value (object and property, with equals, notEquals or contains; with none, until truthy), an object exists (exists), or none is left (gone); or, after input from elsewhere, still. */
declare function state_wait(args?: StateWaitArgs): SondeResult;

interface EventReadArgs {
    /** Text in the message or category. */
    contains?: string;
    /** Most events; 0 gives only lastSequence. */
    limit?: number;
    /** Lowest level. */
    minLevel?: "debug" | "info" | "notice" | "warning" | "error" | "critical" | "alert" | "emergency";
    /** Regex on the message or category. */
    regex?: string;
    /** Only events after this one, oldest first. */
    sinceSequence?: number;
    /** Only these sources. */
    sources?: ("stalls" | "focus" | "windows" | "log" | "signals" | "handover")[];
    /** With the call stacks of focus and signals. */
    stacks?: boolean;
}
/** Read buffered events, newest last. */
declare function event_read(args?: EventReadArgs): SondeResult;

interface EventWaitArgs {
    /** Text in the message or category. */
    contains?: string;
    /** Most events. */
    limit?: number;
    /** Lowest level. */
    minLevel?: "debug" | "info" | "notice" | "warning" | "error" | "critical" | "alert" | "emergency";
    /** Regex on the message or category. */
    regex?: string;
    /** Only events after this one. */
    sinceSequence?: number;
    /** Only these sources. */
    sources?: ("stalls" | "focus" | "windows" | "log" | "signals" | "handover")[];
    /** Longest wait. */
    timeoutMs?: number;
}
/** Wait for matching events and return them: note lastSequence (from event_read or another tool's reply), act, then give it as sinceSequence. */
declare function event_wait(args?: EventWaitArgs): SondeResult;

interface ModelReadArgs {
    /** Only these columns, by number or header text. */
    columns?: unknown[];
    /** Each cell as its display text. */
    compact?: boolean;
    /** Only rows with this in some column's display text. */
    find?: string;
    /** Object spec of a view. */
    object: string;
    /** For trees. */
    parent?: number[];
    /** Roles to read; by default display and every role the model defines. ["display"] reads what each cell shows. */
    roles?: string[];
    /** First row. */
    row?: number;
    /** Rows to read. */
    rows?: number;
}
/** Read the rows of a view, from its item model or without one, or of a model: counts, headers, a range of rows. */
declare function model_read(args: ModelReadArgs): SondeResult;

interface ModelLocateArgs {
    /** Column. */
    column?: number;
    /** A header section instead. */
    header?: "horizontal" | "vertical";
    /** Object spec of a view. */
    object: string;
    /** For trees. */
    parent?: number[];
    /** Row. */
    row?: number;
    /** Scroll it into view first. */
    scroll?: boolean;
}
/** Where a cell of a view is on screen, in window coordinates, for input_click and input_drag. */
declare function model_locate(args: ModelLocateArgs): SondeResult;

interface ActionListArgs {
    /** Only those whose text has this. */
    text?: string;
    /** Window. */
    window?: string;
}
/** List the application's commands (QAction, Qt Quick Controls Action), closed menus' too, with id, text, shortcut, menu path (location) and state. Read the text before triggering anything that deletes, quits or overwrites. */
declare function action_list(args?: ActionListArgs): SondeResult;

interface ObjectInvokeArgs {
    /** A list, or by name. */
    args?: unknown[] | { [key: string]: unknown };
    /** Method name. */
    method: string;
    /** Object spec. */
    object: string;
    /** Time it. */
    timed?: boolean;
}
/** Call an object's slot, signal or Q_INVOKABLE method, e.g. 'click', with up to 10 args. */
declare function object_invoke(args: ObjectInvokeArgs): SondeResult;

interface ObjectSetArgs {
    /** Object spec. */
    object: string;
    /** Property name. */
    property: string;
    /** New value. */
    value: unknown;
}
/** Set a property of an object. */
declare function object_set(args: ObjectSetArgs): SondeResult;

interface StateSnapshotArgs {
    /** Most objects to record. */
    maxObjects?: number;
    /** Object spec to start from. */
    root?: string;
}
/** Record every object in the tree (or under 'root') and its readable properties, for state_diff. */
declare function state_snapshot(args?: StateSnapshotArgs): SondeResult;

interface StateDiffArgs {
    /** Snapshot name, e.g. 's1'. */
    from: string;
    /** Property names to leave out, e.g. ['geometry']. */
    ignore?: string[];
    /** Most changes to list. */
    maxChanges?: number;
    /** Later snapshot to compare with. */
    to?: string;
}
/** Show what changed between a snapshot and now (or another snapshot): objects created (+), destroyed (-), and properties whose value changed (~ object: property old -> new). */
declare function state_diff(args: StateDiffArgs): SondeResult;

interface StateRecordArgs {
    /** How long. */
    durationMs?: number;
    /** Sample at this interval. */
    intervalMs?: number;
    /** Paths measured as one distance. */
    join?: string[][];
    /** Names for object specs. */
    objects: { [key: string]: unknown };
    /** Paths, e.g. 'item.x'. */
    series?: string[];
}
/** Watch property paths for a while: how they changed, hitches (late changes) and jumps (big steps) first. For stutter and animations. */
declare function state_record(args: StateRecordArgs): SondeResult;

interface LayoutExplainArgs {
    /** Object spec. */
    object: string;
}
/** Why a widget or Qt Quick item has its size and place: why it is too small, cut off, hidden or overlapped. */
declare function layout_explain(args: LayoutExplainArgs): SondeResult;

interface LayoutOverflowArgs {
    /** Levels to search. */
    depth?: number;
    /** Most items listed. */
    maxItems?: number;
    /** Object spec of the panel or window. */
    object: string;
    /** Also list texts drawn over each other: where, and the share of the smaller. */
    overlaps?: boolean;
    /** Include overflow that scrolling can reach. */
    scrollable?: boolean;
    /** Ignore up to this many pixels. */
    tolerance?: number;
}
/** Which widgets or Qt Quick items below an object stick out of it: the side, how far, why, and whether clipped. */
declare function layout_overflow(args: LayoutOverflowArgs): SondeResult;

interface SignalWatchArgs {
    /** Object spec. */
    object: string;
    /** Signal; or visibility: widgets in it shown, hidden, deleted. */
    signal: string;
    /** Also record the slots each signal ran. */
    slots?: boolean;
}
/** Record a signal's emissions, with arguments, as events from 'signals'. */
declare function signal_watch(args: SignalWatchArgs): SondeResult;

interface SignalUnwatchArgs {
    /** End every watch. */
    all?: boolean;
    /** From signal_watch. */
    watch?: number;
}
/** End a watch, or all. */
declare function signal_unwatch(args?: SignalUnwatchArgs): SondeResult;

interface SignalTraceStartArgs {
    /** Levels below the root. */
    depth?: number;
    /** Ends by itself after this. */
    durationMs?: number;
    /** Leave out signals matching this regex. */
    exclude?: string;
    /** Object spec of the root, or 'all'. */
    object: string;
    /** Only signals matching this regex, e.g. 'clicked|.*Changed'. */
    signals?: string;
    /** Also record the slots each signal ran. */
    slots?: boolean;
}
/** Record every signal an object and those below it emit: to see what fires when you act. */
declare function signal_trace_start(args: SignalTraceStartArgs): SondeResult;

interface SignalTraceStopArgs {
    /** From signal_trace_start. */
    trace: number;
}
/** End a trace; return each signal that fired, by object, with its count, first and last emission. */
declare function signal_trace_stop(args: SignalTraceStopArgs): SondeResult;

interface AppInfoArgs {
}
/** Name/version, pid, Qt version, endpoints, event filters; GUI: platform, screens, focus, a modal window. */
declare function app_info(args?: AppInfoArgs): SondeResult;

interface AppStatusArgs {
}
/** Whether the main thread is responding; if not, for how long and how many calls wait for it; the last few blocks. With SONDE_THREADED=1 it answers even while the main thread is blocked: use it when other tools time out with "has not responded". */
declare function app_status(args?: AppStatusArgs): SondeResult;

interface AppStallArmArgs {
    /** Default 10000. */
    forMs?: number;
    /** Between samples. */
    intervalMs?: number;
    /** Default 50; max 100. */
    maxSamples?: number;
    /** While it lasts, from this. Default 2000. */
    ongoingAfterMs?: number;
    /** From this long. */
    thresholdMs?: number;
}
/** Before an action that may freeze the UI: sample stalls often, for a while. */
declare function app_stall_arm(args?: AppStallArmArgs): SondeResult;

interface AppFreezeArgs {
    /** 1 to 60000. */
    ms: number;
    /** Its thread instead. */
    object?: string;
}
/** Block the main thread, or an object's, for ms, as a hang would; answers first. */
declare function app_freeze(args: AppFreezeArgs): SondeResult;

interface AppHandoverArgs {
    /** Shown. */
    message?: string;
    /** Who has control. */
    to: "user" | "question" | "show" | "agent" | "close";
    /** Window. */
    window?: string;
}
/** Hand the user control with a message in a panel ('show': record their turn), or say what you are doing. Wait on 'handover' events. */
declare function app_handover(args: AppHandoverArgs): SondeResult;

interface WindowResizeArgs {
    /** New height. */
    height?: number;
    /** Time in ms to let layouts settle. */
    settleMs?: number;
    /** New width. */
    width?: number;
    /** Window. */
    window?: string;
}
/** Resize a top-level window, wait for its layouts to settle, and reply with the size before and after: to check the UI at other sizes (then layout_explain or window_screenshot). */
declare function window_resize(args?: WindowResizeArgs): SondeResult;
