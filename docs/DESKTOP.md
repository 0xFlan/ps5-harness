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
- A centre conversation with a transcript and message composer.
- A right inspector with details for the selected section.
- Native refresh, send, new-session, compute-use and compute-stop controls.

The full harness remains behind the window: tools, skills, missions, peers,
local model, sessions and the same path and URL policy. The window does not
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

To open a project folder, pass `--workspace /absolute/path` to the app. When a
GUI launcher cannot pass arguments, set `PS5H_WORKSPACE` to the same absolute
path before launch. That folder becomes both the read root and the write root.
The harness reads `AGENTS.md`, `CLAUDE.md`, `.hermes.md`, `SOUL.md` and
`.cursorrules` from it at startup. The app still has no folder-picker control.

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
`--peer`. In the native **Compute** section, select a peer that advertises
`compute`, then choose **Use**. **Stop** returns to the configured provider.
`--compute-peer <name>` also works when starting the backend.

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
  and highlighted the row. `--open` is an automation aid for this check. In CI
  the Windows job runs `PS5 Harness.exe --smoke` from the staged bundle with
  only `%SystemRoot%` and `%SystemRoot%\System32` on `PATH`, so every runtime
  DLL must come from the bundle itself. No Windows desktop session shows the
  window yet, and this Mac has no Wine or Windows display. The real Win32
  owner-drawn list, its `LBN_SELCHANGE` handler, active highlight, reopen and
  streamed write-back are driven by `win32_history_test` in the Windows CI job;
  it creates the actual window and listbox rather than a mock. Linux GTK was linked
  and its `--smoke` path ran against the backend; no Linux desktop session was
  available for a live window check. The GTK window does not have the history
  column yet.
- PS5 hardware remains a separate target. This bundle does not replace the
  console package.
