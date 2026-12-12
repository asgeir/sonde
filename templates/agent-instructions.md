<!-- Paste this into your project's CLAUDE.md or AGENTS.md, and adjust the
     paths and names. build/sonde is the sonde program Sonde builds at the top
     of your build directory: change build/ if yours is elsewhere (CLion:
     cmake-build-debug/), or write sonde if it is installed on PATH. Install
     the sonde skill too: see docs/guide/for-agents.md. -->

## Running and checking the application

The application embeds a Sonde server in debug builds. Its `sonde` command is
`build/sonde`, and its MCP tools are `myapp`. Build and restart it with
`build/sonde restart` after each change. Before saying a change to the
application works, check it in the running application: the `sonde` skill
says how. Load it before your first call to a Sonde tool, and before saying a
change works, even when a screenshot seems to show it: a screenshot is one
moment, and misses what changes over steps, what happens twice, and state it
doesn't draw.
