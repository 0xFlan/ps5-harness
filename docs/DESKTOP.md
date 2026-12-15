# Native desktop app for macOS, Windows and Linux

The desktop app is a native window with a native toolkit. It does not use a
browser, a WebView, Electron or HTML.

- macOS: AppKit (`NSWindow`, `NSButton`, `NSTextView`)
- Windows: Win32 (`BUTTON`, `EDIT`, `LISTBOX`)
- Linux: GTK3

The window starts a local `ps5-harness` backend as a child process. The window
talks to that backend over a token-protected loopback JSON API. The backend is
the same harness code used by the console and by `--serve`; it owns the model,
tools, skills, roots, sessions, peers and LAN compute. In desktop mode the
listener binds to loopback and does not serve the HTML workspace.

## Build

```sh
make desktop-bundle
```

This builds the native window and the harness backend, then stages:

- macOS: `build/desktop/PS5 Harness.app` (AppKit)
- Windows: `build/desktop/PS5 Harness\` with `PS5 Harness.exe` (Win32)
- Linux: `build/desktop/ps5-harness/` with `ps5-harness-desktop` (GTK3)

Build requirements:

- macOS: Xcode Command Line Tools; the system AppKit framework.
- Windows: MSYS2 MinGW-w64, `mingw-w64-x86_64-curl` and
  `mingw-w64-x86_64-openssl`. The window uses user32, gdi32 and comctl32.
- Linux: `libgtk-3-dev`, `pkg-config`, curl and OpenSSL development files.

The staging script uses only the Python standard library. It copies the two
executables and writes the platform bundle. It does not bundle Homebrew, MSYS2
or GTK. macOS and Linux use their system curl/OpenSSL/GTK libraries. On Windows,
run `make desktop-bundle` from an MSYS2 MINGW64 shell. The stager reads the PE
imports of both executables and copies every non-system DLL they need, plus the
DLLs those DLLs import, beside `PS5 Harness.exe`. It stops with the DLL name if
one is missing, so it cannot write a bundle that only starts with MSYS2 on
`PATH`.

## First run

macOS:

1. Open `build/desktop/PS5 Harness.app`.
2. If Gatekeeper blocks an unsigned local build, use Control-click, then Open,
   or sign the app for your own Mac.

Windows:

1. Open `build/desktop/PS5 Harness\`.
2. Double-click `PS5 Harness.exe`. SmartScreen may warn about an unsigned local
   executable.

Linux:

1. Open `build/desktop/ps5-harness/`.
2. Run `./launch.sh`, or open `ps5-harness.desktop` and allow launching if the
   file manager asks.

Closing the window stops the child backend and exits the app.

## What the window shows

- A left sidebar with **Workspace**, **Activity**, **Tools**, **Compute** and
  **Model**.
- A **History** column under the sidebar. It lists every saved conversation,
  newest first, with the title, session id, turn count, update time and
  directory. The open conversation is highlighted. Click a row to reopen its
  transcript; the next turn is saved under the same id. The list refreshes at
  start, after a turn, after Fork and after New session. The AppKit and Win32
  windows use the same archive, restore path and row code; the PS5 browser
  workspace shows the same list.
- **Model**, **Effort** and **Reasoning** pickers in the sidebar on macOS and
  Windows. Both windows use the same list and payload helpers. They send the
  same `POST /api/model` form as the PS5 page. Model lists the current choice
  and the built-in presets; Effort sets the reply budget to Auto, 1,024, 4,096,
  8,192 or 16,384 tokens, plus a **Model max** row when the selected model
  advertises a larger reply ceiling; Reasoning sends the provider default,
  `none`, `minimal`, `low`, `medium`, `high`, `xhigh` or `max`. Neither list
  lowers a larger value the backend already holds. A change applies to the
  next turn. A failed or refused
  change puts the pickers back on the values the backend still has, and a turn
  in progress is never interrupted.
- A **Custom endpoint…** sheet on macOS, under the pickers. It sets the base
  URL, model ID, key environment or key file, temperature, reply budget and the
  built-in GGUF path. It sends one `POST /api/model` form with the same fields
  as the PS5 Model panel, so any OpenAI-compatible endpoint is reachable from
  the Mac.
- An **Access…** sheet on macOS, under the model controls, and an **Access…**
  button on Windows beside **Open folder…**. Both change the live sandbox mode
  (read-only, workspace-write or full-access) and the approval policy (never,
  smart or always ask). They call `POST /api/access`, the same route the PS5
  access pill uses. Full access asks for confirmation first. The macOS sheet
  uses a native alert; the Windows window shows its warning in the window and
  changes the Apply button to **Allow full access**.
- An **Open folder…** control on macOS and Windows. It opens a native folder
  panel and restarts the backend with that absolute path as the read and write
  root. The other launch flags are kept. If the new folder fails to start, the
  previous workspace is started again and the window reports the error.
- Keyboard access on macOS: **⌘1–⌘5** open Workspace, Activity, Tools, Compute
  and Model, and **⌘O** opens a folder. The same panels are in the View menu.
- A centre conversation with a transcript and message composer.
- A right inspector with details for the selected section.
- Native refresh, send, new-session, compute-use and compute-stop controls.
- A shared modern, minimal visual style across the three native windows: dark
  graphite surfaces, hairline borders, rounded cards, light primary buttons,
  flat navigation with an active highlight, a pill status badge, and uppercase
  role labels in the transcript. Each window keeps its own native widgets and
  layout; the PS5/browser workspace keeps its animated background and
  controller layout.
- On Linux, the inspector pages follow the sidebar selection (Workspace
  summary, Activity, Tools, Compute, Model), with Refresh above and Fork and
  Checkpoint below.

The full harness remains behind the window: tools, skills, missions, peers,
local model, sessions and the same path and URL policy. Desktop creates
`~/.ps5h/skills` at startup for agent-created local skills unless `skills_dir`
or `--skills` selects another folder. The window does not
contain a browser or a web page.

## Configuration and workspace root

The native app passes its command-line arguments to the harness backend. Start
it from a terminal to use a config or other harness options:

```sh
# macOS
"build/desktop/PS5 Harness.app/Contents/MacOS/PS5Harness" \
  --config config.json

# Windows
"build\desktop\PS5 Harness\PS5 Harness.exe" --config config.json

# Linux
./build/desktop/ps5-harness/ps5-harness-desktop --config config.json
```

With no config and no root flags, the backend uses a stable per-user workspace:
`$PS5H_HOME/.ps5h/workspace` (or `$HOME/.ps5h/workspace`, or
`%USERPROFILE%\.ps5h\workspace` on Windows). The desktop window starts the
backend with `--desktop`, so Finder, Explorer and Linux file managers do not
expose `/` or the launch directory by accident.

To open a project folder, pass `--workspace /absolute/path` to the app, or use
**Open folder…** in the window. When a GUI launcher cannot pass arguments, set
`PS5H_WORKSPACE` to the same absolute path before launch. That folder becomes
both the read root and the write root. The harness reads `AGENTS.md`,
`CLAUDE.md`, `.hermes.md`, `SOUL.md` and `.cursorrules` from it at startup. An
explicit `--workspace` value wins over `PS5H_WORKSPACE`.

`allowed_roots` and `read_roots` still control file access. The desktop flag
does not widen them.

## LAN compute

The native window exposes the same compute controls as the harness API. A node
can offer its local model to authenticated peers:

```sh
./build/harness --local-model --local-model-path model.gguf \
  --share-compute --node studio-mac --serve 8787 --serve-token <token>
```

The peer needs a normal mesh link: its URL and serve token, in `peers` or with
`--peer`. In the native **Compute** section, select **Auto (LAN pool)** to try
all reachable shared peers with failover, or select one peer that advertises
`compute`, then choose **Use** / **Use selected**. **Stop** returns to the
configured provider. Auto stays visible whenever a peer link exists and is
disabled until a shared compute peer answers; the browser panel uses the same
rules. `--compute-peer <name|auto>` also works when starting the backend.

Native **Tools** shows the peer list, a peer picker, a task field and **Ask**.
The button calls `POST /api/peers/ask` through the backend, so peer tokens stay
out of the window; the PS5 browser workspace has the same controls under
**Peers**.

Only the on-device model is shared. Cloud provider keys are never shared. A
peer gets the model endpoint, not files, tools or session content.
The serving node accepts one compute request at a time. Tokens grant full access
to the node that issued them; use this only on a trusted LAN.

## Access control and approvals

The backend applies the sandbox mode and approval policy before every tool. The
window shows the active mode and policy in the status line. When an approval is
waiting, the window shows a native prompt:

- macOS: an AppKit alert.
- Windows: a Win32 message box.
- Linux: a GTK dialog.

Approve once or deny. If the window closes or the timeout expires, the action is
denied. A direct shell command uses the same policy.

The macOS **Access…** sheet, the Windows **Access…** window and the PS5 access
pill change the mode and policy while the app runs. `POST /api/access` takes
`sandbox` and/or `approvals`, and returns the new status. The server refuses
the change while a turn runs, so the model cannot widen its own reach in the
middle of a turn. A change to `full-access` needs `"confirm": true`; all three
interfaces show a warning and ask before they send it. The next tool call uses
the new policy.

Start the app with a mode and policy:

```sh
"build/desktop/PS5 Harness.app/Contents/MacOS/PS5Harness" \
  --workspace /absolute/project --sandbox workspace-write --approvals smart
```

The same values can come from `sandbox` and `approvals` in the config, or from
`PS5H_SANDBOX` and `PS5H_APPROVALS`.

## Packaging notes

- The app is not code-signed, notarized or auto-updated.
- macOS and Windows need their system libraries. Linux needs GTK3 at runtime.
  The Windows bundle includes its MinGW, curl and OpenSSL DLLs when built in
  MSYS2.
- The native window has chat, activity, tools, peers, compute and model
  inspection. The PS5/remote `--serve` listener still serves the embedded
  browser workspace; the desktop app does not open or embed it.
- A desktop backend is started with `--desktop`. It binds its API to
  `127.0.0.1`, returns `404` for `/`, `/index.html`, `/favicon.ico` and
  `/tile-icon.png`, and does not print a browser URL or token. It keeps the
  token-protected `/api/*` JSON routes that the native window needs.
- The macOS window was checked locally with an AppKit snapshot and two seeded
  conversations: the History column showed both rows with their ids, one turn,
  UTC update time and directory, and `--open <id>` restored that transcript
  and highlighted the row. A second snapshot checked the pickers' layout. A
  third opened the Custom endpoint sheet with `--custom-snapshot`: the base
  URL, model, key, temperature and budget fields, the local GGUF checkbox and
  Cancel/Apply were visible on the dark sheet. A fourth opened the Access sheet
  with `--access-snapshot`: both popups showed the live mode and policy, and
  the warning text and Cancel/Apply were visible. `--open`, `--snapshot`,
  `--custom-snapshot` and `--access-snapshot` are test-build automation aids
  for these checks. After the shared visual refresh, the main window and an
  open seeded conversation were snapshotted again to check the palette,
  navigation highlight, cards, buttons and transcript role spacing.
- `make test` builds `build/ps5h-desktop-test` with `PS5H_TEST_HOOKS` and runs
  `--control-test`. It starts a real backend and activates the real
  `modelPicker`, `effortPicker` and `reasoningPicker` targets and actions,
  then checks `/api/state` reports the chosen model, the 4,096-token budget and
  `high` reasoning effort. It opens a second workspace through
  `openFolderButton` (the test build supplies the path instead of the native
  panel), checks `/api/sessions` for the new cwd, opens a missing folder, and
  checks the backend and `/api/sessions` are back on the previous workspace,
  Send and the input are enabled and the error label is visible. It then opens
  the Access sheet, chooses Read-only and Always ask, applies, and checks
  `/api/state`; it reopens the sheet, restores Workspace write and Never ask,
  and checks the state again. It then chooses Full access and Always ask,
  clicks the **Allow full access** button in the real native alert, checks
  `/api/state` for full-access, and restores Workspace write and Never ask. This
  is a real window and process test, not a screenshot; no person clicked the
  controls. The native `NSOpenPanel` is system UI and is bypassed in this test.
  The test then starts a loopback peer fixture, adds its link, checks that
  **Auto (LAN pool)** is visible but disabled before a probe, probes it through
  the API, and checks that Auto enables. It selects Auto through the real
  picker and **Use** button, checks `/api/state` and `/api/compute` for the
  `auto` route, clicks **Stop compute**, and checks the model returns to the
  configured provider. Finally it opens **Tools**, selects `stub-peer`, enters
  a task and clicks the real **Ask** button, checking the echoed answer and
  that the fixture received the peer token and task.
- `desktop_model_test` checks the shared picker list, labels and payloads, then
  applies the same model, reply budget, reasoning effort and workspace restart
  against a live backend. Both native windows use these helpers, so a change
  that diverges from the macOS form fails this test. It also drives the shared
  Windows Access window state machine against a live backend: the first Apply
  on Full access returns the warning state and sends nothing, and `/api/access`
  stays `workspace-write`/`never`; the second Apply emits `confirm: true` and
  lands `full-access`/`manual`; the restore emits `workspace-write`/`never`
  without a confirm and `/api/access` shows it. This headless run proves the
  shared state machine on macOS; the Win32 window is driven under Wine below.
- In CI the Windows job runs `PS5 Harness.exe --smoke` from the staged bundle
  with only `%SystemRoot%` and `%SystemRoot%\System32` on `PATH`, so every
  runtime DLL must come from the bundle itself. It also builds
  `build/ps5h-desktop-controls.exe` with `PS5H_TEST_HOOKS` and runs
  `--controls-test`: that starts a real backend, moves the real Model, Effort
  and Reasoning comboboxes through their `CBN_SELCHANGE` handlers, opens two
  workspaces through the real Open folder handler, checks the state, the
  session rows and the failed-folder rollback, then opens the Access window,
  picks Full access and Always ask, clicks Apply once, waits for the warning
  with no Access request, clicks Apply again, checks `/api/state` for
  full-access/manual, and restores Workspace write and Never ask. It then
  applies a large model's limits, chooses the Model max row, and checks that
  `/api/state` keeps 65,536 reply tokens, a 1,048,576-token context window, a
  3,600-second timeout and `xhigh`, with the transcript limit set to
  `(1048576 - 65536) * 4` characters. It then applies a small model's
  1,024/32,768/45/`low` values, checks the five quick budget rows, the 1,024
  budget body and the 126,976-character transcript limit. The test picks the
  first model whose id differs from the live state. It records the restored
  status text before a later snapshot can replace it, then waits up to the step
  deadline for that record, the rollback flag, the ws2 session row, and enabled
  input and send controls. The same test now starts a loopback peer fixture,
  adds its link, probes it, selects **Auto (LAN pool)** in the real Compute
  picker, stops compute, opens **Tools**, asks `stub-peer` a task through the
  real **Ask** button and checks the echoed answer and token. The real Win32
  owner-drawn list, its `LBN_SELCHANGE` handler, active highlight, reopen and
  streamed write-back are driven by `win32_history_test`; it creates the actual
  window and listbox rather than a mock. This host has no Wine, so the new
  Windows controls steps are MinGW compile-checked here and run under Windows
  CI or `make win32-wine-test`.
- `make win32-wine-test` proves the complete Windows test set on a non-Windows
  host. `tools/win32_wine_test.py` builds the backend, production desktop app,
  test-hook controls app, `harness_e2e`, `mcp_fixture` and every Windows test
  executable from the current tree with MinGW-w64 `-Werror` into a fresh
  temporary directory, stages them in a `build/` layout, and runs all 36
  checks under Wine: the Windows `make test` executables
  (`policy_surface_test`, `core_test`, `resources_test`, `runtime_test`,
  `hardening_test`, `agents_test`, `skills_test`, `memory_test`, `context_test`,
  `hooks_test`, `recall_test`, `subagent_test`, `acp_test`, `permissions_test`,
  `mcp_test` with `mcp_fixture`, `recon_test`, `mission_test`, `session_test`,
  `power_tools_test`, `stream_test`, `checkpoint_test`, `web_tools_test`,
  `media_tools_test`, `console_ui_test`, `desktop_sessions_test`,
  `desktop_model_test`, `win32_history_test`, `federation_test`, `garlic_test`,
  `compute_agent_test`, `server_test`, `home_tile_test` and `e2e_agent_test`),
  the Win32 `--controls-test`, and the production app's `--text-roundtrip` and
  `--smoke` check (which also confirms the backend wrote its loopback listener
  line to `desktop.log`). It removes test-created temporary state from the Wine
  prefix and deletes the fresh build directory unless
  `PS5H_KEEP_WIN_BUILD=1`; a failed step exits non-zero with the failing test
  and its output. Set `PS5H_WIN_PREFIX`, `PS5H_WIN_CXX`, `WINE` or `WINEPREFIX`
  when the tools are not in the default locations. The last run passed all 36
  checks and printed `win32 wine test: ok`, including `win32 history: ok rows=2
  opened=sess-win-newer turns=2 painted=1`, `windows controls: ok model=gpt-4o
  large=65536/1048576/xhigh small=1024/32768/low folder=ws2 rollback=1
  access=full`, `windows text roundtrip: ok`, `desktop smoke: ok` and `e2e
  provider tests passed`. Linux GTK was linked and its `--smoke` path ran
  against the backend; no Linux desktop session was available for a live
  window check. The GTK window does not have the history column yet.
- PS5 hardware remains a separate target. This bundle does not replace the
  console package.
