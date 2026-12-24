# Chores

A Qt Widgets to-do list. `chorestore.{h,cpp}` holds the chores (a
`QStandardItemModel` with an id per chore, saved as JSON); `main.cpp` is the
window. `chorestore_test.cpp` tests the store.

## Build and test

```bash
cmake -S . -B build -G Ninja      # once
cmake --build build
ctest --test-dir build --output-on-failure
```

## Running and checking the application

The application embeds a Sonde server, so you can look at it and drive it
while it runs. Use it to check a change in the running application before
saying it works.

- **Build and (re)start:** `sonde restart`. It builds, replaces the copy it
  started before, and waits until the application is ready. On a build error
  it prints the end of the build output and exits with status 2.
- **The chores file** is `.sonde/state/chores.json`. It survives restarts,
  as a user's file does. Delete it (with the application stopped) to start
  from an empty list.
- **Talk to it through the `chores` MCP tools** (`mcp__chores__*`). They
  survive restarts. A call that fails with "closed the connection before
  answering" was cut off by a restart; send it again. One that says the
  application crashed, don't.
- **Screenshots to keep** (for a ticket, say): `mkdir -p shots`, then
  `sonde --image shots/NAME.png window_screenshot '{"window": "choresWindow"}'`
  saves one as a file.
- **Its output:** `sonde log -n 100`. `event_read` gives the same Qt log,
  filterable; the application logs every chore it adds, removes and loads.
- **Stop it** when you are done: `sonde stop`.

Check results at the Qt level, not only on screen: `model_read` on
`choreList` for the chores (with `"roles": ["display", "checkState"]` for
ticks), `object_inspect` for a widget's state, `event_read` for the log.
To click a chore, ask `model_locate` where it is first. `input_keys` with
`Space` on `choreList` ticks the current chore.

How to check a change:

1. Reproduce the problem first, with the tools, and note exactly what you saw.
2. Make the change, `sonde restart`, and repeat the same steps.
3. Run the tests.
4. Say what you verified and how. If something could not be checked, say so.
