# 0031: The public API, for 1.0

| | |
|---|---|
| **Status** | Implemented (released in 0.9.0 and 1.0.0) |
| **Created** | 2026-12-01 |
| **Updated** | 2026-12-02 |
| **Implemented in** | "Rework the public API for 1.0, as design 0031 decided" (2026-12-01), released in 0.9.0; `GuiThread` removed in "Release 1.0.0" (2026-12-02) |
| **Related** | [0002](0002-core-server.md) (the server), [0003](0003-object-tree.md) (the object tree), [0004](0004-gui-integrations-and-input.md) (GUI integrations), [0025](0025-installing-as-a-package.md) (the package and its versions), [0027](0027-tool-names-and-token-cost.md) (tool names), [0028](0028-one-command-and-one-directory.md) and [0030](0030-sonde-command-in-cpp.md) (the command and the project directory) |

## Summary

Before 1.0, Sonde decides what it promises to keep stable, and fixes what
in its public API it wouldn't want to keep for the whole of 1.x. This
document sets that promise for each public surface: the C++ API, the tools,
the command, the files, the environment and the CMake package. It then
reviews the C++ API, header by header, against a few principles agreed
with the user, and lists the changes to make first. The ones that break
code are grouped into one release, 0.9, so users migrate once, and 1.0
follows straight after.

## Motivation

Until 1.0, a minor release may change anything ([using.md](../guide/using.md)
says so, and the package only accepts the same minor version). After 1.0
users will expect to upgrade within 1.x without changing their code. So
everything public becomes hard to change, including its mistakes.

**Goals:**
- Say exactly what 1.x promises, and what it doesn't.
- Make the C++ API consistent, so it can be learnt from a few headers.
- Remove the traps: calls that must happen in an order nobody checks, and
  arguments that are easy to get wrong.
- Keep the headers clean, so including one brings in only what its
  interface needs.
- Have the means to deprecate before 1.0, since the promise needs them.

**Non-goals:**
- New features. What's missing but can be added in 1.x without breaking
  anything is listed, and left for later.
- A stable ABI (see "The promise").
- Reviewing the tools' names and arguments again. 0027 did that; this
  document only sets their promise.

## Design

### What is public

| Surface | What it is | Where |
|---------|-----------|-------|
| The C++ API | The 16 headers in `src/*/sonde/`, without `_p.h` | Doxygen reference |
| The tools | Their names, arguments and `structuredContent` | [using.md](../guide/using.md), `tools/list` |
| The command | `sonde`'s commands, options and exit statuses; `sonde-bridge` | `sonde help` |
| The files | `.sonde/config.json`, the trust file, the template libraries | [using.md](../guide/using.md) |
| The environment | `SONDE_HTTP`, `SONDE_LOCAL`, `SONDE_TOKEN`, `SONDE_THREADED`, `SONDE_NON_NATIVE_DIALOGS`, `SONDE_QML_DEBUG`, `SONDE_QML_LIBRARY`, `SONDE_TRUST_FILE`, `SONDE_URL` | [using.md](../guide/using.md) |
| The CMake package | `find_package(Sonde)`, the targets `Sonde::Core`, `Gui`, `Widgets`, `Quick`, the `SONDE_BUILD_*` options | [using.md](../guide/using.md) |

### The promise

Within 1.x:

- **The C++ API stays source compatible.** Code that builds with 1.0
  builds with any 1.x, without new warnings unless it uses something
  deprecated. Things are deprecated in a minor release, with
  `[[deprecated]]` and a note that says what to use instead, and removed
  only in 2.0.
- **The ABI is stable within a minor version only** (1.2.0 to 1.2.5, not
  1.2 to 1.3), as now: the shared libraries' SOVERSION stays
  `major.minor`, and the package keeps asking for the same minor version.
  Sonde is linked statically by default, and a shared build is rebuilt
  with the application anyway, so a stable ABI would freeze
  `GuiIntegration` and the structs for little gain.
- **Structs only grow at the end.** `ToolDefinition`, `ServerLimits`,
  `Event` and the others may get new fields in a minor release, after the
  existing ones, with defaults that keep the old behaviour. Code that
  initialises them by position keeps working.
- **`GuiIntegration` may get new virtual functions** in a minor release,
  always with a "not handled" default, so an integration written for 1.0
  still builds.
- **The tools:** a tool or argument isn't renamed or removed. New tools,
  new optional arguments and new `structuredContent` fields may be added.
  Tool descriptions and text output are written for models and may change
  in any release.
- **The command, the files, the environment and the CMake package:** no
  command, option, file, key, variable, target or option is renamed or
  removed, and a file written by 1.0 is read by every 1.x. Text output and
  error messages may change; scripts should use exit statuses and `--json`
  where there is one.
- **Not promised:** the format of human-readable text, such as
  `ObjectTree::describe()`, `Event::toLine()` and every message; anything
  in a `_p.h` header or a `*Private` class; the wire protocol beyond what
  MCP itself specifies.

### What 1.0 adds to make the promise possible

1. **`<sonde/version.h>`**, generated by CMake: `SONDE_VERSION_MAJOR`,
   `SONDE_VERSION_MINOR`, `SONDE_VERSION_PATCH`, `SONDE_VERSION_STR`, and
   `SONDE_VERSION_CHECK(major, minor, patch)` for `#if`, as Qt has. Plus
   `Sonde::version()` for the version that is linked. Included by
   `types.h`, so every Sonde header brings it.
2. **`SONDE_DEPRECATED(text)`,** which expands to `[[deprecated(text)]]`,
   and `SONDE_DISABLE_DEPRECATED_BEFORE`, so a user can check that their
   code uses nothing deprecated, as with Qt's macro of the same name.
3. **A section "Stability" in [using.md](../guide/using.md)** that states
   the promise above.

### Principles

The review applies these. They are preferences, for judgement, not rules
to apply mechanically; a later document may weigh them differently.

- **Hard to use wrongly.** A precondition is enforced by the types where
  it can be: a value that must be set before something happens is a
  constructor argument, not a setter that is too late afterwards.
- **Loud when used wrongly anyway.** Where only a check at run time can
  catch a mistake, Sonde says so with a `qCritical()` that names what was
  done wrong and what to do instead, and also with a `Q_ASSERT` where
  carrying on would be undefined behaviour. A debugging tool shouldn't
  tolerate misuse quietly: the developer would rather know.
- **Results are returned, not written through pointers.** A value or an
  error is an `Expected<T>`, an error alone an `Expected<void>`, and a
  value that may be absent, with nothing to explain, a `std::optional<T>`.
  Several values are a struct, for structured bindings.
- **No `bool` arguments.** `f(view, index, true)` doesn't say what `true`
  is; an enum does.
- **Strong types where a plain number could be misread.** Durations are
  always `std::chrono` types. A plain integer is fine where its context
  rules out another reading, as for `Event::sequence` or
  `ServerLimits::maxRequestBytes`.
- **Clean headers.** A class with behaviour keeps its members behind a
  d-pointer, so its header includes only what its interface needs. Plain
  data stays a plain struct, so it can be built field by field and with
  braces.

### Errors and results

**`Sonde::Error`**, in a new header `<sonde/expected.h>`:

```cpp
enum class ErrorKind { Failed, NotHandled };
struct Error {
    QString message;
    ErrorKind kind = ErrorKind::Failed;
};
```

A struct rather than a `QString`, so that a code or other detail can be
added in 1.x. `NotHandled` is only for `GuiIntegration` hooks (below).

**`Sonde::Expected<T, E = Error>` and `Sonde::Unexpected<E>`,** Sonde's
own, since C++17 has no `std::expected`. They have exactly the part of
`std::expected` and `std::unexpected` that code is likely to use:
construction from a `T` or an `Unexpected<E>`, `has_value()`,
`explicit operator bool`, `value()`, `error()`, `operator*`,
`operator->` and `value_or()`; and `Expected<void, E>`. Nothing else, so
that code written against them also compiles against `std::expected`.
The monadic functions (`and_then`, `transform`) are left out for now,
and can be added in 1.x without breaking anything.

The choice between Sonde's and the standard one is never made by the
compiler that builds the application. If `__cpp_lib_expected` chose, a
library built as C++17 and an application built as C++23 would disagree
about the type in the same signatures. So `Expected` stays Sonde's own
throughout 1.x; 2.0 may make it an alias of `std::expected`.

**`GuiIntegration` hooks** return `Expected<T>`, with
`Unexpected(Error{ {}, ErrorKind::NotHandled })` (spelled
`Sonde::notHandled()`) meaning "not mine, ask the next integration". A
hook that knows the object but can't answer (it is hidden, say) returns
a `Failed` error that says why. The `Gui::` functions that dispatch to
the hooks never return `NotHandled`: if no integration handles a
request, they say so as a `Failed` error.

### ABI and d-pointers

- **`Sonde::PrivatePtr<T>`**, in `<sonde/privateptr.h>`: a `unique_ptr`
  whose `const` accessors return `const T *`, like
  `std::experimental::propagate_const`, which MSVC doesn't have. About 40
  lines; public only because the classes' layouts use it.
- **Classes with behaviour use it:** `Server` (which has a `unique_ptr`
  now), `EventSource`, `LogEventSource` and `StallEventSource`.
  `ToolResult`, a value type, uses `QSharedDataPointer`, which already
  detaches on a non-`const` access. `ToolCall` and `TrustRequest` are
  handles whose copies share one state on purpose, and keep their
  `shared_ptr`.
- **Plain data stays plain:** `ToolDefinition`, `ResourceDefinition`,
  `ResourceContents`, `Event`, `ServerLimits`, `OverflowFacts`,
  `OpenPopup`, `TrustFile`, and the new `ScreenRect`.

### The C++ review

Each finding says what's wrong, what to do, and whether that breaks code
("breaking") or not. The breaking ones are all made in 0.9, together,
with the migration in the changelog. What is missing but can be added
later without breaking anything is listed at the end.

#### Results and errors

**R1. Geometry is returned through two out-pointers** (breaking).
`Gui::objectGeometry(QObject *, QWindow **, QRectF *)` and
`Gui::cellGeometry(…, QWindow **, QRectF *)`, and the two
`GuiIntegration` hooks of the same names, return a `bool` and write a
window and a rectangle. Each caller declares two variables first, and
checks a `bool` that says neither "not handled" nor "hidden". Instead:

```cpp
struct ScreenRect { QWindow *window = nullptr; QRectF rect; };
Expected<ScreenRect> objectGeometry(QObject *object);

if (const auto where = Gui::objectGeometry(button)) {
    const auto [window, rect] = *where;
    …
}
```

and the same for `cellGeometry()`.

**R2. `cellGeometry()` has a `bool scroll` argument** (breaking, with R1).
Make it `enum class ScrollToCell { No, Yes }`.

**R3. "Not handled" is said three ways** (breaking). `Gui::layoutInfo()`
returns `std::optional`; `Gui::overflowFacts()` returns an empty struct,
which is also a valid answer ("doesn't clip, isn't a decoration");
`GuiIntegration::objectForWindow()` returns `nullptr`, which is also how
it says "use the window itself". Every hook that one integration answers
(`grabWindow`, `objectGeometry`, `objectForWindow`, `children`,
`objectAt`, `model`, `cellGeometry`, `layoutInfo`, `overflowFacts`)
returns an `Expected` as above, and so does the `Gui::` function for it.
The hooks that every integration is asked (`openPopups`, `movingViews`,
`appInfo`) keep returning lists and objects, since an empty one is a
real answer.

**R4. `ObjectTree::jsonToVariant()` returns a `bool` and writes the
value through a pointer** (breaking). Instead:
`Expected<QVariant> jsonToVariant(const QJsonValue &, QMetaType)`.

**R5. Errors are written through `QString *` out-parameters** (breaking).
`ObjectTree::find()`, `Gui::findWindow()` and `Gui::grabWindow()` take an
optional `QString *errorMessage`; `jsonToVariant()` a required
`QString *error`. They return `Expected<QObject *>`, `Expected<QWindow *>`
and `Expected<QImage>` instead.

#### Strong types

**R6. Durations are `int` milliseconds** (breaking). `ServerLimits` has
`requestTimeoutMs`, `sessionIdleTimeoutMs` and `guiResponseTimeoutMs`;
`StallEventSource` takes `int thresholdMs` and returns `int threshold()`,
whose name has lost the unit. Use `std::chrono::milliseconds`, and drop
the `Ms` suffixes: `requestTimeout`, `sessionIdleTimeout`,
`guiResponseTimeout`, `StallEventSource(std::chrono::milliseconds threshold = 250ms)`.

**R7. `Schema::property()` takes its JSON type as a string** (breaking).
`Schema::property("strnig", …)` compiles. Use
`enum class JsonType { String, Integer, Number, Boolean, Array, Object }`.

#### Preconditions

**R8. Two settings must be made before something else happens, and
nothing enforces it** (breaking).
- `EventSource::setDescription()` only works before the source is added:
  the server copies the description into `event_read` and `event_wait`
  then, and a later change is lost without a word. The description
  becomes a constructor argument,
  `EventSource(QString name, QString description = {}, QObject *parent = nullptr)`,
  and the setter goes.
- `Server::setThreading()` only works before the first `listen*()`. The
  threading becomes a constructor argument,
  `Server(ServerThreading threading, QObject *parent = nullptr)`, and the
  setter goes. `Server(QObject *parent = nullptr)` stays, and reads
  `SONDE_THREADED` as now; an explicit argument overrides the
  environment.

**R9. Misuse that only a run-time check can catch is quiet** (not
breaking). Each of these gets a `qCritical()` that says what to do
instead:
- `installQuickIntegration()` called after a QML engine exists (the
  object tree can find one), which leaves `qml_binding` with C++
  properties only.
- `ObjectTree::` and `Gui::` functions called off the GUI thread, and
  `Server` functions called off the server's thread (all but
  `EventSource::emitEvent()`). These also `Q_ASSERT`, since carrying on
  races with the GUI.

#### Names

**R10. `ServerThreading::GuiThread` means "the server's thread"**
(breaking). Rename it to `ServerThread`, keeping `GuiThread` as a
deprecated alias in 0.9 only.

**R11. Installers that register one tool end in `Tool`, the rest in
`Tools`.** `installQmlEvalTool()` and `installQmlBindingTool()` are right
as they are. No change; recorded because it looks like an inconsistency
and isn't.

**R12. `GuiIntegration::model()` and `Gui::modelFor()`.** The names
differ because the functions do: `modelFor()` also accepts a model, and
falls back to a `model` property. No change; their documentation should
say so in one line each.

#### Headers

**R13. `server.h` names its implementation classes as friends** (not
breaking). `HttpTransport`, `LocalTransport`, `ToolCallPrivate` and the
public `ToolCall` reach into `Server::d`. Route them through
`ServerPrivate`, so `server.h` names only `ServerPrivate`.

**R14. Private members are in public headers** (not breaking).
`EventSource`, `LogEventSource`, `StallEventSource` and `ToolResult` keep
their members inline, so `stalleventsource.h` includes `QTimer`,
`QElapsedTimer` and `<functional>` for its private members. Move them
behind d-pointers, as "ABI and d-pointers" says.

#### What is missing (all additive, for 1.x)

- `Server::hasResource()` and `resourceUris()`, as for tools.
- `Server::removeEventSource()`. Destroying the source works now.
- `Gui::unregisterIntegration()` and `ObjectTree::remove*Provider()`.
- `installCoreTools(Server &)` for an application without QtGui: the
  introspection tools, the log and the stall source. Now only
  `installStandardTools()`, in `Sonde::Gui`, adds the two event sources.
- A synchronous tool handler that is given the session id: now a tool
  needs `addAsyncTool()` for that, and can finish at once.
- `and_then()` and `transform()` on `Expected`.

### What else is reviewed

**The tools** were renamed and reviewed in 0027, for 0.5. Nothing to
change.

**The command and the files** were designed in 0028 and kept by 0030.
`tools/sonde`, the Python stub, is removed in 0.9 as the changelog
announces, so it isn't part of 1.0.

**The environment** is listed in full in [using.md](../guide/using.md)'s
table of variables. Nothing to change.

### The plan

1. **0.8.0**, as planned: the C++ `sonde`, and the ticket-triage example.
   No API change.
2. **0.9.0:** everything above: `version.h`, the deprecation macros,
   `Expected`, `PrivatePtr`, R1 to R10, R13 and R14, the stability
   section, and `tools/sonde` removed. The changelog gives a
   before-and-after for each breaking change.
3. **1.0.0, straight after 0.9:** 0.9 without the deprecated `GuiThread`,
   so that 1.0 starts with nothing deprecated. This is a choice for this
   release, not a rule: a later major release may well want a longer
   trial before it.

## Alternatives considered

**A stable ABI within 1.x,** as Qt has. `GuiIntegration` couldn't get new
virtual functions (it would need reserved slots, or a second interface
for each addition), and structs couldn't grow. The users this helps link
Sonde dynamically and upgrade it without rebuilding their application;
for a library linked statically by default and used in debug builds,
there are hardly any. (The d-pointers this document adds are for clean
headers, not for the ABI.)

**No promise, staying at 0.x.** Users already treat the API as stable:
the release guide tells them to call `setLimits()`, and the examples are
copied. A version number that never reaches 1.0 makes them guess.

**Keeping Qt's older style, with `bool` results and out-parameters,** as
`QString::toInt(bool *ok)` has. Familiar, but every caller declares
variables first, and it can't say "not handled" apart from "failed".

**`std::optional<QString>` for functions that only return an error.**
`if (const auto e = f())` would then mean that `f()` *failed*, the
reverse of every other result. `Expected<void>` reads like the rest.

**`std::optional<Expected<T>>` for the hooks,** with an empty optional
for "not handled". Precise, but clunky in every hook and every caller.
A distinguished error says the same.

**Choosing `std::expected` when the compiler has it.** The library and
the application could then disagree about the type (see "Errors and
results").

**Reading `EventSource` descriptions when `tools/list` is built,** as the
first draft proposed for R8. It makes a late `setDescription()` work, but
the constructor argument makes it impossible to get wrong.

**Strong types for `Event::sequence` and byte counts.** Their names and
context already exclude another reading; see "Principles".

**A long trial between 0.9 and 1.0.** It would find mistakes before they
are frozen, but 1.0 would then carry 0.9's deprecated names, or break
again. This time the review is thorough enough to go straight on.

## Implementation notes

Built on the branch `api-0.9`, in the order of "The plan", one step at a time:
the groundwork, the d-pointers, the results, the strong types and constructor
arguments, the loud failures, then the documentation.

- **Some `Gui::` functions stay plain.** `objectForWindow()` always has an
  answer: what an integration reports, else the window itself, so it returns a
  `QObject *` that is never null. `objectAt()` and `modelFor()` return a
  pointer, `nullptr` meaning "nothing there", which has nothing to explain.
  Their hooks return `Expected`, as R3 says. `ObjectTree`'s providers keep
  returning `std::optional`: "absent" there means "ask the next one", with
  nothing to explain either.
- **Two helpers make results short to write:** `Sonde::failure(message)` and
  `Sonde::notHandled()`, which return an `Unexpected<Error>`.
- **`Expected` compares with a value,** as `std::expected` does: equal if it
  holds an equal value, so an error is never equal to `nullptr`. The tests
  rely on it (`EXPECT_EQ(find(spec), object)`).
- **`Expected::value()` on an error stops the program** with the error's
  message (`qFatal()`), where `std::expected` throws: Sonde doesn't rely on
  exceptions, and ignoring an error there is a bug in the caller.
- **`JsonType` is in `namespace Sonde`,** not `Sonde::Schema`, so a call reads
  `Schema::property(JsonType::String, ...)`. `jsonTypeName()` gives the JSON
  name.
- **`SONDE_VERSION_CHECK()` multiplies instead of shifting:** a shift of a
  signed value trips clang-tidy's `bugprone-signed-bitwise` in the code that
  uses the macro, and the preprocessor can't cast to unsigned.
- **R9 found two crossings inside the server.** The event flush, on the
  sessions' thread, called the public `sendLogMessage()` and
  `notifyResourceUpdated()`. Both were safe, since they only post to the
  sessions' thread, but the new checks stopped them. The work moved to
  `ServerPrivate`, which the flush calls; the public functions check the
  thread and call it.
- **`installQuickIntegration()` checks only its first call,** since later
  calls are allowed and debugging started with the first. It finds an engine
  that is a child of the application object, or behind a Qt Quick window's
  items; one with no parent and no window yet can't be found.
- **R6 and R8 for the event sources were done with R14,** since their
  constructors were rewritten for the d-pointers anyway.
- **From the review of `api-0.9`:** `ToolResult` has no move operations, since
  a defaulted move over `QSharedDataPointer` left the moved-from result without
  contents, and any call on it dereferenced null; a copy only adds a reference.
  `Expected` gained the rest of `std::expected`'s comparisons: with another
  `Expected` (which didn't compile before: the two value comparisons were
  ambiguous) and with an `Unexpected`, with `Error` comparing kind and message.
  `window_resize` resizes through an object only if it has a `size` property,
  now that `objectForWindow()` returns the window itself.
- **A flaky test found on the way:** `ServerTest.InitializeNegotiatesVersionAndReportsCapabilities`
  checked `sessionStarted` straight after the reply. In WorkerThread mode the
  reply comes from the worker and the signal is posted to the main thread, so
  it failed when the machine was busy. It waits for the signal now.
- **The package accepts any newer 1.x** (2026-12-07, decided with the user
  after the full review). "The package keeps asking for the same minor
  version" mixed up two things. `find_package` only decides what an
  application is built against, and it is then built against that
  version's headers, which every 1.x keeps building; the binary interface
  of programs already built is what the SOVERSION, still `major.minor`,
  protects. So `SondeConfigVersion.cmake` is `SameMajorVersion` now:
  `find_package(Sonde 1.8)` finds 1.12, and an application no longer has to
  raise that line for every minor release.

## Decisions

Settled with the user on 2026-12-01:

1. **The ABI** is stable within a minor version only. D-pointers are
   still used, for clean headers, through a `const`-correct pointer of
   Sonde's own.
2. **The findings:** structured results instead of out-parameters (R1);
   enums instead of `bool` arguments (R2); an `Expected` of Sonde's own,
   with the part of `std::expected`'s interface that lets it be swapped
   later (R3 to R5), with `Expected<void>` for an error alone and a
   distinguished error for "not handled"; strong types for durations
   (R6); preconditions enforced by the types, and misuse reported loudly
   where they can't be (R8, R9); `ServerThread`, with `GuiThread` for 0.9
   only (R10); d-pointers through `ServerPrivate` and for the event
   sources (R13, R14).
3. **The order:** 0.9 and 1.0 back to back, this time.
4. **Strong types beyond durations** are a preference, not a rule: a
   plain value is fine where its context excludes another reading.

Decided while writing it up: `Server`'s environment variable is
overridden by an explicit threading argument; `Expected` starts without
the monadic functions; R7 (`JsonType`) follows from the principles.

## References

- The public headers: `src/core/sonde/`, `src/gui/sonde/`,
  `src/quick/sonde/`, `src/widgets/sonde/`.
- The versions and SOVERSION: `cmake/SondeInstall.cmake`.
- What users are told now: [using.md](../guide/using.md) (versions),
  [release.md](../guide/release.md) (keeping a tool list stable).
