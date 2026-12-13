# 0023: A library of QML windows, and trusting it

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-30 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Add a library of QML templates, and trust for it" (2026-11-30) |
| **Updates** | [0011](0011-qml-windows.md) |
| **Updated by** | [0034](0034-instruments.md) (Sonde's own library, settings for templates), [0028](0028-one-command-and-one-directory.md) (the project library) |
| **Related** | [0006](0006-containers.md) (applications in containers), [0010](0010-agent-loop.md), [0013](0013-models-state-and-layout.md) (`qml_eval`), [0018](0018-endpoints-per-checkout.md) (checkouts) |

## Summary

`ui_open` (0011) opens a QML window that the agent writes, bound to
application objects that it names. The QML is gone when the window closes,
and the next session writes it again. This document proposes keeping such
windows as named templates:
- in a **project library**, `.sonde/qml/` in the checkout, committed and
  reviewed with the code;
- in a **user library**, `~/.config/sonde/qml/`, for windows that suit any
  application.

`ui_open` opens one by name, and new tools list, read, save and delete
them. Because a template is code that stays, the application only opens a
template whose content the user has trusted. Trust is recorded in a trust
store by the hash of each file, in the way `direnv allow` works.

## Motivation

Agents write useful debugging windows: a frame-time graph, a live view of a
model, a log filtered to one category, a plot of packet ages
([packet-lag.md](../examples/packet-lag.md)). Today each one is thrown away.
A user who wants "the network debug suite" again has to describe it again,
and gets a slightly different window each time.

Since 0011 a window takes its application objects through `objects`, so a
window written against names (`scene`, `player`) is already reusable. What
is missing is somewhere to keep it, a way to find it, and a rule for when
stored QML may run.

Goals:
- An agent, or a person, can save a window under a name and open it later,
  in another session, with one call.
- A team can share project templates through the repository, and one person
  can keep templates that work in every application.
- An agent can find out which templates exist and what each one expects
  before it writes a new window.
- QML that nobody chose to run doesn't run by habit: not a template that
  arrived with `git pull`, and not one saved while working in another
  project.
- It works for an application in a container (0006), where the agent and
  the application see different filesystems.

Non-goals:
- **A security boundary against the agent.** An agent that can run
  commands can grant trust itself (see "What trust protects against"), and
  `ui_open` still takes QML text directly. Trust guards against QML
  nobody read, not against an agent that set out to run code.
- **Release builds.** Like the rest of 0011, this is debug builds only.
- **Sharing templates between machines** in any way other than the
  repository.

## Design

### The two libraries

| Library | Where | For |
|---------|-------|-----|
| Project | `.sonde/qml/` in the checkout | Windows bound to this application's object names. Committed. |
| User | `sonde/qml/` in `QStandardPaths::GenericConfigLocation` (`~/.config/sonde/qml/` on Linux and macOS) | Windows that work in any application: event logs, signal monitors, frame times. |

Not `~/.cache`: anything there may be removed at any time, and templates
are files someone wrote on purpose.

**Finding the project library.** The application doesn't know where its
checkout is. It looks for `.sonde/qml/` in the directory of its executable
and each directory above it, then in its working directory and each one
above that. A build directory inside the checkout finds it, and so does a
copy started from the IDE, with no configuration. `SONDE_QML_LIBRARY`
replaces the search with a directory of its own, for a build outside the
checkout or an application in a container. `app_info` gives both
directories, or says that none was found.

The project library's directory is the **checkout root** the trust store
uses (see below): the directory that holds `.sonde/`.

When a name exists in both libraries, the project's template wins, and the
list shows the user template as hidden by it.

### A template

A template is one `.qml` file, `<name>.qml`, with a comment header that
Sonde reads and QML ignores:

```qml
// sonde-template
// description: Frame times of a window, as a scrolling graph with a 16 ms line.
// object: window = QQuickWindow
// object: player? = objectName:player
// written-for: viewer
import QtQuick
import "components"

Window { ... }
```

- **`description`** is required, one line, and it is what the list shows.
- **`object: <name> = <spec>`** names an object that the template expects,
  with a default object spec. The caller's `objects` replace these defaults
  by name. A name ending in `?` is optional: if its spec finds nothing, the
  name is `null`, and the reply says so. A required object that isn't found
  is an error that names the template and the spec, since it usually means
  the template is stale.
- **`written-for`** is optional: the application it was written for (the
  `serverInfo` name). The list shows it, and opening it in another
  application adds a line to the reply. It isn't refused, since a user
  template is meant to be reused.

Names are lower case, `[a-z0-9][a-z0-9-]*`, at most 64 characters. They are
names, never paths.

**Components.** The library directory is the template's base URL, so
`import "components"` finds `.sonde/qml/components/`. Templates share
pieces such as a `LogView`, a `Plot` or a `Dashboard` there: an agent can
build a dashboard component once, and later fill a new template with the
panels a particular bug needs. A component is a plain QML file named after
its type (`Plot.qml`), with no header; the list shows components apart from
templates, and a template opens only by its own name. The user library has
its own `components/`, imported the same way from its templates. Templates
are loaded from their
file URL, not with `setData` as `ui_open` loads text, so relative
imports and line numbers in errors refer to the real files. After a save,
the engine's component cache is cleared, so the next open sees the new
version.

### Tools

Installed with the QML window tools, by `installQmlWindowTools()`.

- **`ui_open`** takes `template: "<name>"` in place of `qml`, exactly
  one of the two. `objects` merges with the header's defaults. Everything
  else (`title`, `replace`, `acceptFocus`, the 16-window limit) is
  unchanged. The reply names the template and its file, and lists
  optional objects that weren't found.
- **`ui_template_list`** lists both libraries: templates (name, library,
  description, expected objects, `written-for`) and components (type name,
  library), each with whether it is trusted here. With `name`, it returns
  that file's source, and for a template its header too.
- **`ui_template_save`** takes `name`, `qml`, `library` (`project` or
  `user`, default `project`), `component` (default false) and `replace`
  (default false: an existing name is an error).
  - A template must have a header (a description is required, the object
    specs must parse), and it is compiled without being created.
  - A component's name is its QML type name, so it starts with a capital
    letter (`Plot`, saved as `components/Plot.qml`). It is compiled as a
    component, which checks its syntax and imports.
  - If a check fails, nothing is written. At most 256 KiB.
  - It creates the library directory if needed, and for the project library
    only below a checkout root it found or `SONDE_QML_LIBRARY`, never
    somewhere new.
- **`ui_template_delete`** takes `name`, `library` and `component`.

A set of windows, a "debug suite", is several `ui_open` calls, one per
template. The agent can make them in a row, so there is no suite file.

The instructions text and `templates/agent-instructions.md` tell the agent
to look at `ui_template_list` before writing a new window, and to save a
window worth keeping, with a description, when the user asks for something
reusable.

### Trust

**What trust protects against.** Running QML that nobody in this session
chose:
- a project template that arrived with a clone or a `git pull`, or that
  changed in one, and that an agent opens because the instructions say
  "look at the library first";
- a user template that an agent saved while working in another project,
  perhaps after reading a file that misled it, and that now runs here.

It does not protect against the agent itself. An agent can run the trust
command, just as it can run `direnv allow`, and it can pass any QML to
`ui_open` as text. The guide says so plainly.

**The store** is `sonde/trust.json` in `GenericConfigLocation`, or the file
`SONDE_TRUST_FILE` names. That variable is for:
- **an application in a container,** which would otherwise read the
  container's own `~/.config`. The guide shows a bind mount of the host's
  trust file, so that `sonde trust` on the host is what the application
  sees;
- **the tests,** which use a trust file in a temporary directory.

`sonde trust` reads the same variable, so both always agree. Each entry
gives:
- the SHA-256 of one file's content;
- where it is trusted: everywhere, or in one checkout root;
- how it was trusted (`user` or `saved`), when, and the path and name it
  had then, for the listing.

**Trust is by content, not by folder.** A template that changes, in any
way, is no longer trusted. Content that was trusted once is trusted in
every checkout, so a new worktree doesn't ask again for templates you
already accepted.

**Every file is checked, not only the template.** The template's engine
gets a `QQmlAbstractUrlInterceptor` that sees each file loaded from a
library directory, components included. An untrusted file stops the load.
A component that changed is caught even when the template that imports it
didn't change.

**Granting trust.**
- **The user** runs `sonde trust <name>...`, which prints each file
  that will be trusted, its library and its hash, and records them as
  trusted everywhere. `sonde trust --list` shows the store, with each
  entry's file and whether that file still matches. `--revoke <name>`
  removes a file's entries. `--all` trusts every file in the project
  library at once, for a repository you have reviewed.
- **Saving** through `ui_template_save`, a template or a component,
  records the new content as trusted in the current checkout only. The agent that wrote it can open it at once, in this
  project. In another checkout, or another project, it needs the user's
  `trust` like any other file. That covers the cross-project case without
  a second step for every save.
- **A file the agent writes directly** to the library, with no tool, is
  untrusted until the user trusts it. The refusal says how.

**The refusal** says which file, why ("new", "changed since you trusted
it", "saved in another checkout") and what to do: "read
`.sonde/qml/frame-times.qml`, then run `sonde trust frame-times`". An
agent then shows the user that command, rather than working around it.
When the application asks its user itself, the reply says that instead
(see the next section).

### Asking the user in the application

The command works everywhere, but it means leaving the application for a
terminal. An application can instead ask its user itself, in its own UI,
when a template isn't trusted:

```cpp
namespace Sonde {

/// One file that needs the user's trust, and why.
struct TrustFile {
    QString name;          // "frame-times", or "components/Plot.qml"
    QString path;          // full path on disk
    QString reason;        // "new", "changed since you trusted it", "saved in another checkout"
    QByteArray sha256;
    QString source;        // the file's content, for showing it
};

/// A pending request. A value type, copied freely; the first grant() or
/// deny() answers it, later ones do nothing.
class TrustRequest {
public:
    QString templateName() const;
    QList<TrustFile> files() const;
    void grant(TrustScope scope = TrustScope::Everywhere); // or TrustScope::ThisCheckout
    void deny();
};

/// Returned by installQmlWindowTools().
class QmlTemplateTrust : public QObject {
    Q_OBJECT
Q_SIGNALS:
    void trustRequested(Sonde::TrustRequest request);
};

}
```

- **Only when someone listens.** If nothing is connected to
  `trustRequested`, `ui_open` refuses at once, with the command, as
  above. If something is, `ui_open` waits for the answer, up to two
  minutes. Its reply says the user was asked, and what they answered, or
  that they didn't answer in time.
- **The answer is a method on the request,** not a token: the request
  isn't a `QObject`, so it is in no object tree, and only the code that
  received the signal holds it. `grant()` writes the same entries
  `sonde trust` would.
- **The prompt gets no protection from the tools.** The agent could click
  "Trust" in it, as it can click anything else, and it can already show
  any UI it likes through `ui_open`. Guarding one window would suggest
  a boundary that the rest of the design says isn't there. A user who
  doesn't trust their agent runs it somewhere isolated, such as a
  devcontainer (see Decisions).
- **Debug builds only,** with the rest of the QML tools. Sonde doesn't
  provide a dialog: the application knows how its UI should ask. An
  example in the guide shows one in a few lines of QML.

MCP elicitation, where the client asks the user, would reach the user even
when the application's window is hidden, and outside the agent's reach
entirely. It is a later document, since the core server doesn't support it
yet; the signal suits the application's own UI, and both can exist.

**Only templates.** `ui_open` with `qml` text, and `qml_eval`, are not
affected. They run what the client sends in this session, as they do today.

## Alternatives considered

- **`~/.cache`:** may be removed at any time, and templates aren't
  something that can be rebuilt.
- **No tools, only files the agent writes itself:** an agent can usually
  write to the library directly, but not to an application in a container,
  and a direct write isn't checked. Listing would also need the agent to
  parse every header itself.
- **Trusting a folder by its path,** as VS Code trusts a workspace: one
  approval would then let every later `git pull` through, which is the
  case trust is for.
- **Asking through an MCP tool** ("do you trust this?"): the agent would be
  the one answering.
- **Asking through MCP elicitation,** which a client shows to the user, not
  the model: outside the agent's reach entirely, but not every client
  supports it and Sonde doesn't implement it yet. Left for a later
  document; see "Asking the user in the application".
- **A token the application passes back to grant trust:** a method on the
  request does the same, and the request, not being a `QObject`, can't be
  found through the object tree.
- **Trust only at the file level the tools write**, with no URL
  interceptor: a changed component would slip through under a trusted
  template.
- **A separate manifest file** for each template, instead of a header: two
  files to keep together, and easier to get out of step.
- **Signing templates:** a key to manage, for a debug tool, and it would
  still be the agent holding the key.

## Implementation notes

"Add a library of QML templates, and trust for it" (2026-11-30). Where it
differs from the design above:

- **The configuration directory** is `$XDG_CONFIG_HOME/sonde`, or
  `~/.config/sonde`, on Linux and macOS alike, and `%LOCALAPPDATA%/sonde` on
  Windows. `GenericConfigLocation` would have been `~/Library/Preferences` on
  macOS, which neither the design's `~/.config` nor `sonde` expected.
  Since "Fix the QML template tests on Windows" (2026-11-30),
  `$XDG_CONFIG_HOME` also wins on Windows when it is set to an absolute path.
  Without it, the tests' temporary configuration was ignored on Windows, so
  tests running in parallel shared the user's real library and trust file,
  and failed at random. CI's first Windows run found this ([0024](0024-continuous-integration.md)).
- **Finding the project library** has a second step. Without a `.sonde/qml/`
  above the executable or the working directory, the first directory above
  them with `.sonde` or `.git` is the checkout, and its
  `.sonde/qml/` (not created yet) the library. Otherwise the first
  `ui_template_save` in a project would have nowhere to go.
- **QML text is checked too,** for library files it loads by path: the guard
  is on the engine, so it sees every load, and a library file is a library
  file however it is reached.
- **A grant from the application** is recorded with `"how": "app"`, beside
  `"user"` (`sonde trust`) and `"saved"`.
- **`sonde trust` reads only the shell's environment** for
  `SONDE_QML_LIBRARY` and `SONDE_TRUST_FILE`, not the configuration's `env`:
  for an application in a container, those name paths inside the container.
  It takes a template's name, a component's type name (`Plot`) or its path
  in the library (`components/Plot.qml`), which is how refusals name them;
  `--user` picks the user library.
- **An untrusted file is redirected** to a local path that doesn't exist. An
  unknown URL scheme might have been tried over the network, which makes the
  load asynchronous, and ui_open refuses those.
- **Trust requests in a row:** a refused template hides what it imports, so
  granting one can lead to a request for its components. At most eight per
  call.
- **The guide's example of asking the user is in C++** (a `QMessageBox`), not
  QML: `TrustRequest` is a plain value type, not something QML can call
  without a wrapper of the application's own.

## Decisions

Discussed on 2026-11-30, from the questions in the first draft, and
accepted the same day:

1. **No suite file.** Several windows are several `ui_open` calls, which
   the agent can make in a row.
2. **Components are saved through the tools** (`component: true`), since an
   agent in front of a container can't write the library itself, and a
   reusable `Dashboard` component that templates fill in is a main use.
3. **Containers use `SONDE_TRUST_FILE` and a bind mount** of the host's trust
   file. The tests use the same variable.
4. **The application can ask its user,** through a `trustRequested` signal
   with a request it answers by `grant()` or `deny()`. The first draft also
   closed the prompt's window to the tools while it asked; that was
   dropped. The agent can already do and show almost anything in the
   application, so isolating the agent, in a devcontainer for example, is
   the answer to an agent one doesn't trust, not a guarded dialog. MCP elicitation is left for a later document.
5. **`installQmlWindowTools()` returns the `QmlTemplateTrust` object**
   instead of nothing. Code that ignores the result still compiles.

## References

- `src/quick/qmlwindowtools.cpp`, `sonde/qmlwindowtools.h` (to be changed)
- `tools/sonde` (the `trust` command)
- [using.md, "Windows the agent writes in QML"](../guide/qml-windows.md#windows-the-agent-writes-in-qml),
  [release.md](../guide/release.md), `templates/agent-instructions.md`
- `tests/gui/test_qmlwindows.cpp`
