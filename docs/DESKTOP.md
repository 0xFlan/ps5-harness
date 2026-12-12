# Desktop app for macOS, Windows and Linux

The harness is already a host program: the console is optional and no PS5 is
needed to build it or use its tools. "Standalone" here means one harness
executable plus a small launcher that starts the local workspace in a desktop
window. It does not mean a native GUI toolkit or a bundled copy of every system
library.

The window is the installed Chromium, Chrome or Edge browser in `--app` mode.
When no app-capable browser is found, the harness opens the default browser.
The page is the same workspace as the console build, with a desktop layout and
mouse and keyboard controls.

## Build

```sh
make host
make desktop-bundle
```

`make host` builds `build/harness` (`build/harness.exe` on Windows). The bundle
target calls `python3 tools/build_desktop.py` and stages a folder under
`build/desktop/`:

- macOS: `PS5 Harness.app`
- Windows: `PS5 Harness\` with `Launch.cmd`
- Linux: `ps5-harness/` with `launch.sh` and `ps5-harness.desktop`

The staging script uses only the Python standard library. It copies the
executable and writes launchers; it does not bundle Homebrew, MSYS2, `libcurl`
or OpenSSL. Those stay system dependencies:

- macOS: the Homebrew `curl` and OpenSSL libraries used by the host build.
- Windows: the MinGW-w64 runtime and the curl/OpenSSL DLLs on `PATH`.
- Linux: the distribution's `libcurl` and OpenSSL packages.

If the local-model archives are present at build time, the harness includes
llama.cpp and can serve a GGUF model. A build without them still runs every
other feature; `--local-model` then reports that the runtime is unavailable.

## First run

macOS:

1. Open `build/desktop/PS5 Harness.app`.
2. If Gatekeeper blocks an unsigned local build, use Control-click, then Open,
   or build and sign the app for your own Mac.

Windows:

1. Open `build/desktop/PS5 Harness\`.
2. Double-click `Launch.cmd`. SmartScreen may warn about an unsigned local
   executable.

Linux:

1. Open `build/desktop/ps5-harness/`.
2. Run `./launch.sh`, or open `ps5-harness.desktop` and allow launching if the
   file manager asks.

The harness chooses a free port, listens on the LAN interfaces with the normal
serve token, and prints the workspace address. It opens the loopback URL with
`?desktop=1`; the page then uses the desktop layout, hides the gamepad and
on-screen keyboard controls, and enables mouse and keyboard shortcuts. To run
the same workspace in a normal browser tab, start the binary with `--serve`
instead of `--desktop`.

The listener is not loopback-only. The token is the credential, just as with
`--serve`. Do not expose the port to the public internet.

## Configuration and tool roots

The desktop flag changes how the workspace starts and how it is displayed. It
does not widen the agent's file access. Tool roots still come from
`allowed_roots` and `read_roots` in the config file.

With no config and no root flags, `--desktop` uses a stable per-user workspace:
`$PS5H_HOME/.ps5h/workspace` (or `$HOME/.ps5h/workspace`, or
`%USERPROFILE%\.ps5h\workspace` on Windows). It creates the directory and saves
the session there. This is deliberate: Finder and Windows shortcuts may start
the binary with `/` or another unrelated working directory. Only that workspace
is a root; the rest of the home directory is not exposed.

Use a config for a stable desktop workspace:

```sh
./build/harness --desktop --config config.json
```

The session file is written inside a write root, as it is for `--serve`. Keep
that path out of secrets and outside folders you do not want the agent to
change.

## Share compute on the LAN

A node can offer its local model to other authenticated harness nodes:

```sh
./build/harness --desktop --local-model --local-model-path model.gguf \
  --share-compute --node studio-mac
```

- `--share-compute` is opt-in. It offers only the in-process local model, on
  the existing loopback model port. Cloud provider keys are never shared.
- The peer still needs a normal mesh link: the peer's URL and serve token,
  configured with `peers` or `--peer`. A token grants the same full access as
  the web API, so use it only on a trusted LAN.
- The Compute panel lists peers that advertise `compute`. Selecting one routes
  model completions for this harness through that peer's local model until you
  stop the route.
- To start with a peer route, use `--compute-peer <name>` after configuring the
  link. If the link or the peer's compute offer is missing, startup fails with
  an error instead of silently using a cloud provider.
- The serving node bounds requests by size and timeout and runs one compute
  request at a time. A busy node refuses a second request rather than queueing
  an unbounded number.
- Raw compute uses the peer's token on `POST /api/compute/v1/chat/completions`.
  It does not expose the peer's files or tools. The calling agent still runs
  its own tools locally against the returned model text.

Discovery finds candidates on the LAN, but a token is still required to join
the mesh. Do not expose the listener to the public internet.

## Limits

- The app is not code-signed, notarized or auto-updated.
- The binary is dynamically linked; copy it to another machine only with its
  runtime libraries available.
- The desktop window belongs to the browser. Closing it stops the window, not
  necessarily the harness process; stop the harness process from the terminal
  that started it.
- Windows and Linux launchers come from the same staging script, but this
  machine has no Windows or Linux runtime check for them. Actual window
  behaviour still depends on the installed browser.
- PS5 hardware remains a separate target. This bundle does not replace the
  console package.
