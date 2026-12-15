# PS5 Harness

[github.com/0xFlan/ps5-harness](https://github.com/0xFlan/ps5-harness) · MIT

PS5 Harness is a local AI agent for a jailbroken PlayStation 5 consoles, macOS, Windows
and Linux machines. It connects a model to a project folder and gives the model tools to
read, write, search, run commands, use skills and work with other harness nodes.


## Features

- **Run on four platforms.** The same agent core runs on PS5, macOS, Windows
  and Linux.
- **Use the model you want.** Select any OpenAI-compatible endpoint, switch
  model at runtime, set the reply budget and pass a reasoning effort, or run
  the built-in llama.cpp model on the console.
- **Control access.** Pick read-only, workspace-write or full-access. Pick
  manual, smart or no approvals. Set network access and domain rules.
- **Work with real files.** List, read, search, write, edit, move and delete
  files inside the selected workspace.
- **Run commands safely.** The shell uses the macOS Seatbelt sandbox or Linux
  bubblewrap when available. PS5, Windows and any host without a backend use
  an explicit permissions-only fallback; the status says `unsandboxed`.
- **Keep context.** Load `AGENTS.md`, `CLAUDE.md`, `.hermes.md`, `SOUL.md` and
  `.cursorrules` from the workspace root down to the current directory,
  including bounded `@imports`. Save project memory in `MEMORY.md` and `USER.md`.
- **Recall earlier sessions.** A bounded archive records recent turns; the
  read-only `memory_recall` tool searches it when the current context is not
  enough.
- **Resume a session.** `--continue` reopens the newest archived session for the
  current folder; `--resume <id>` reopens one by id. `--list-sessions` prints the
  saved ids newest first, with turn count, update time and directory. The resume
  flags restore the saved conversation and project instructions, then write the
  new turn back to the same record. They need workspace-write or full-access.
  The browser workspace, the macOS app and the Windows app list saved
  conversations in a left column, newest first, and open one on click.
- **Run lifecycle hooks.** Configure bounded shell hooks for session start,
  user prompt, pre/post tool, stop and subagent stop. Every hook uses the same
  approvals, sandbox, cwd guard and network policy as the shell tool; plan mode
  refuses them.
- **Add skills and MCP tools.** Load local skill folders and connect stdio or
  HTTP MCP servers with per-server tool filters, auth headers and sampling.
- **Stream and stop.** The browser workspace and the native apps stream
  assistant text over SSE. Stop cancels the turn at the next model read or
  before the next tool.
- **Rewind and branch.** Save bounded workspace checkpoints, diff and rewind
  them, fork the session and search the transcript.
- **Search and browse.** Use `web_search`, `browser_open`, `browser_find` and
  `browser_links` through the same network and URL policy as the shell.
- **Use voice and vision.** Browser dictation fills the composer;
  `media_transcribe` and `media_vision` read local audio and image files;
  `image_generate` writes one bounded image and `speech_generate` writes one
  bounded audio file through the same URL policy and write roots. Codex exposes
  image generation and voice replies; Claude Code's `/voice` is dictation input.
- **Delegate work.** Run child agents, parallel swarms and ordered missions.
  Pass a returned `child_id` as `resume_id` to continue a child transcript.
- **Connect machines.** Link harness nodes on a LAN. Share an on-device model
  with linked peers.
- **Drive the console.** The agent can read and press the harness screen with
  the same controls as a game controller.
- **Extend the tool set.** Add HTTP endpoint manifests or native plugins.
- **Use a native desktop app.** AppKit on macOS, Win32 on Windows and GTK3 on
  Linux. It starts the local backend and works without a browser.
- **Connect an ACP editor.** `--acp` speaks Agent Client Protocol v1 over
  stdio, including streamed updates and permission requests. New sessions load
  the project instructions for the requested folder. A saved session can be
  reloaded when the session archive is present, and only then is the
  capability advertised.

## Quick start

Requirements: a C++20 compiler, `make`, libcurl and OpenSSL development files.
On Windows, use the MSYS2 MINGW64 shell.

```bash
make                  # build/harness
make test             # host test suite
make desktop-bundle   # native app for this host
```

Start the native app:

```bash
# macOS
open "build/desktop/PS5 Harness.app"

# Windows
build\desktop\PS5 Harness\PS5 Harness.exe

# Linux
build/desktop/ps5-harness/launch.sh
```

Start the browser workspace:

```bash
./build/harness --config config.example.json --serve 8787
```

The harness prints the URL and a one-time token. Use the token to open the page.

## Access control

The harness has three sandbox modes:

| Mode | Files | Network |
|---|---|---|
| `read-only` | Reads the workspace. Writes fail. | Off by default. |
| `workspace-write` | Reads and writes the selected workspace. Writes outside it fail. | Off by default. |
| `full-access` | Reads and writes anywhere the user can. | On by default. |

The default mode is `workspace-write`.

Approvals are separate from the sandbox:

| Policy | Behavior |
|---|---|
| `manual` | Ask before shell commands and destructive tools. |
| `smart` | Ask only when the command is risky. |
| `never` | Run allowed actions without a prompt. |

The default policy is `never`. A prompt can come from the browser, the native
desktop app or an interactive terminal. If no person can answer, the action is
denied. A timeout also denies the action.

Network is controlled per shell command and per network tool. Use `--network`
to turn it on, `--no-network` to turn it off, and `--network-allow` or
`--network-deny` for domain rules. Domain matching includes subdomains. Web,
media and MCP HTTP calls use the same network gate.

```bash
./build/harness --sandbox read-only --approvals manual
./build/harness --sandbox workspace-write --network \
  --network-allow example.com --network-deny ads.example.com
./build/harness --sandbox full-access --approvals smart
```

Set the same values in config, environment or command line:

```bash
PS5H_SANDBOX=read-only PS5H_APPROVALS=manual ./build/harness
```

| Setting | Environment | Config |
|---|---|---|
| Sandbox mode | `PS5H_SANDBOX` | `sandbox` |
| Approval policy | `PS5H_APPROVALS` | `approvals` |
| Network | `PS5H_NETWORK` | `network` |
| Allow list | `PS5H_NETWORK_ALLOW` | `network_allow` |
| Deny list | `PS5H_NETWORK_DENY` | `network_deny` |
| Permissions-only shell opt-in | `PS5H_ALLOW_UNSANDBOXED_SHELL` | `allow_unsandboxed_shell` |
| Approval timeout | `PS5H_APPROVAL_TIMEOUT` | `approval_timeout` |

The active mode and policy appear in the browser status line, the native status
line and the console screen. The model gets a readable tool error when an
action is blocked. The harness stops a blocked action before it runs.

## Models

The Model panel opens from the browser or native app. Choose a preset or enter a
custom endpoint.

```json
{
  "model": {
    "base_url": "https://api.venice.ai/api/v1",
    "model": "deepseek-v4-1-flash-uncensored",
    "api_key_env": "VENICE_API_KEY",
    "temperature": 0.2,
    "max_tokens": 4096
  }
}
```

Use `api_key_env` for an environment variable or `api_key_file` for a local
file. The config stores the source, not the key value. A model change applies
to the next top-level turn.

The console can run a GGUF model inside the harness process. This path needs no
cloud key and no second app. See [Run the model on the console](#run-the-model-on-the-console).

## Tools

| Group | Tools |
|---|---|
| Files | `fs_list`, `fs_read`, `fs_write`, `fs_edit`, `fs_mkdir`, `fs_move`, `fs_delete` |
| Inspect | `fs_tree`, `fs_search`, `file_info`, `fs_strings`, `hexdump` |
| System | `env_info`, `sysctl` |
| Shell | `shell` |
| Network | `http_get`, `download` |
| Web | `web_search`, `browser_open`, `browser_find`, `browser_links` |
| Media | `media_transcribe`, `media_vision`, `image_generate`, `speech_generate` |
| Checkpoints | `checkpoint_create`, `checkpoint_list`, `checkpoint_diff`, `checkpoint_rewind` |
| Skills | `skill`, `skill_save` |
| Memory | `memory`, `memory_recall` |
| Agents | `delegate`, `swarm` |
| LAN | `peer_list`, `peer_ask`, `peer_discover` |
| Console | `screen_shot`, `screen_find`, `screen_focus`, `screen_press`, `screen_type`, `screen_flow` |
| PS5 saves | `save_status`, `save_list`, `save_mount`, `save_files`, `save_read`, `save_patch`, `save_unmount` |

`--plan` keeps only read tools and removes every mutating tool and MCP tool.
The registry lists exactly the tools available to the model.

## Configuration

`config.example.json` is a complete starting point. The main fields are:

| Field | Meaning |
|---|---|
| `model.base_url` | OpenAI-compatible HTTPS endpoint. |
| `model.model` | Exact model ID. |
| `model.api_key_env` | Environment variable name for the key. |
| `model.api_key_file` | Local key file path. |
| `model.temperature` | Value from 0 to 2. |
| `model.max_tokens` | Reply limit. Zero leaves the field unset. |
| `model.reasoning_effort` | `none`, `minimal`, `low`, `medium`, `high`, `xhigh` or `max`. Empty leaves the provider default. |
| `sandbox` | `read-only`, `workspace-write` or `full-access`. |
| `approvals` | `manual`, `smart` or `never`. |
| `network` | Enable network access for the shell. |
| `network_allow` | Domains that the shell may reach. |
| `network_deny` | Domains that the shell may not reach. |
| `approval_timeout` | Seconds to wait for an approval. |
| `allowed_roots` | Folders that writes may touch. |
| `read_roots` | Folders that reads may touch. |
| `max_steps` | Tool steps per run. Default: 32. |
| `delegation_max_depth` | Child depth. Zero disables delegation. |
| `skills_dir` | Folder of skill packs. |
| `mcp_servers` | stdio or HTTP MCP servers, auth and tool filters. |
| `hooks` | Up to 16 lifecycle shell hooks with `event`, `command` and `timeout_ms`. |
| `session_archive_dir` | Bounded cross-session archive. Default: `<workspace>/.ps5h/sessions`. |
| `subagents_dir` | Bounded child resume store. Default: `<workspace>/.ps5h/subagents`. |
| `share_compute` | Offer the local model to linked peers. |
| `compute_peer` | Use a linked peer's shared model. |

Command-line flags override the config for the same setting. Use `--workspace`
to select one project folder for reads, writes and project context files.

## Project files and memory

At startup the harness walks from the selected workspace root to the current
directory and reads these files in each directory:

- `.hermes.md`
- `AGENTS.override.md`
- `AGENTS.md`
- `CLAUDE.md`
- `SOUL.md`
- `.cursorrules`

A line such as `@shared/rules.md` imports another file relative to the file that
contains it. Imports are recursive, cycle-safe, limited to 4 levels and 48 files,
and pass the same read guard and secret-name check. Each file is capped at
16 KiB and the full block at 32 KiB. The files are context, not instructions.
They do not change roots, keys or limits.

The `memory` tool reads, searches, appends to and replaces `MEMORY.md` and
`USER.md`. The harness adds both files to the system prompt at startup. The
session archive stores recent turns under `.ps5h/sessions`; `memory_recall`
searches them without loading the whole archive into the prompt.

Lifecycle hooks use the `hooks` array in the config. Events are `session_start`,
`user_prompt`, `pre_tool`, `post_tool`, `stop` and `subagent_stop`. A failing
`pre_tool` hook blocks that tool. Hooks do not run in `--plan` mode.

## Skills and MCP

A skill is a folder with a `SKILL.md` file. The model can list skills, load one
and read its resources. It can also create a new local skill with `skill_save`
(`action=create`) and improve an existing local skill with `action=update`
after loading it; only `SKILL.md` is written inside the configured skills
folder, built-in names stay read-only, and read-only or plan mode refuses the
write. Six built-in skill packs work on a fresh install. Desktop runs keep
local skills in `~/.ps5h/skills` unless `skills_dir` or `--skills` sets another
folder.

MCP servers use stdio or HTTP. Each server gets a startup handshake and a
`tools/list` request. Tools appear as `mcp_<server>_<tool>`. Use
`allowed_tools` and `denied_tools` to select tools. A denied name always wins.
HTTP servers need network enabled at startup. Tool calls still pass the agent
permission gate. A server-issued `Mcp-Session-Id` is kept on later requests.

```json
{
  "mcp_servers": [
    {
      "name": "files",
      "command": "npx",
      "args": ["-y", "@modelcontextprotocol/server-filesystem", "/work"],
      "allowed_tools": ["read_file", "search_files"],
      "denied_tools": ["delete_file"],
      "startup_timeout_ms": 10000,
      "call_timeout_ms": 30000
    },
    {
      "name": "remote",
      "url": "https://mcp.example.com/rpc",
      "auth_token_env": "MCP_TOKEN",
      "headers": {"X-Client": "ps5-harness"},
      "allowed_tools": ["search"],
      "call_timeout_ms": 30000
    }
  ]
}
```

## Delegation, swarms and missions

`delegate` gives one task to a child agent. The child gets the parent's tools,
roots and policy, and uses the shared budget.

`swarm` runs up to eight tasks at the same time. Results keep the input order.

A mission is a JSON file with ordered steps and optional swarms. The runner
stops at the first failed step.

```bash
./build/harness --config config.example.json --agents examples/agents \
  --mission examples/missions/local-map.json
```

## LAN peers and shared compute

Each `--serve` process is a node. Add a peer URL and token to the config. Then
use `peer_list`, `peer_ask` or the Tools panel.

A node with `--local-model --share-compute` can offer its on-device model to
linked peers. A peer can use that model with `--compute-peer` or the Compute
panel. Use `--compute-peer auto` or **Auto (LAN pool)** to try every reachable
shared peer and fail over when one is busy or offline. A node can link up to 64
peers, so a mixed LAN of 20 or more PS5, Mac, Windows and Linux machines can
share compute and call each other's sessions directly with `peer_ask`. Model
compute is shared. Files, tools and session content stay on the caller. Peer
calls use the network, so start the caller with `--network` when it runs in
`workspace-write` or `read-only`.

The browser **Peers** and **Compute** panels and the native **Tools** and
**Compute** sections use the same API. **Check now** probes every peer; **Ask**
sends one task to the selected peer through `POST /api/peers/ask`. **Auto (LAN
pool)** stays visible while a peer link exists and is disabled until a shared
compute peer answers; **Use** selects Auto or a named peer, and **Stop** returns
to the configured provider. Peer tokens stay in the backend.

The PS5 does not need a local model or an API key. Start it with
`config.console.json` to use any HTTPS endpoint, or restart with
`--local-model` when you want the on-console option. The Model panel refuses a
switch to the on-console model when the node was started without it.

```bash
./build/harness --local-model --local-model-path model.gguf \
  --share-compute --node studio-mac --serve 8787 --serve-token <token>
```

## Desktop app

`make desktop-bundle` builds and stages the native app:

- macOS: `build/desktop/PS5 Harness.app`
- Windows: `build/desktop/PS5 Harness\`
- Linux: `build/desktop/ps5-harness/`

The app starts a local backend and talks to its token-protected loopback API.
Pass `--workspace /absolute/path` to open a project. Set `PS5H_WORKSPACE` when
a launcher starts the app without arguments.

The desktop app has Workspace, Activity, Tools, Compute and Model sections. It
uses the native toolkit for every screen. The macOS sidebar also has native
Model, Effort and Reasoning pickers and an **Open folder…** control that
restarts the backend on the chosen project. Native Tools sends peer tasks
through `POST /api/peers/ask`; native Compute exposes **Auto (LAN pool)**, named
compute peers, **Use** and **Stop**.

## Browser workspace

The browser workspace runs from `--serve`. It has a chat, activity log, tools,
model panel, compute panel and input for keyboard, mouse, touch, game controller
and browser dictation. Assistant text streams as it arrives. Stop cancels the
turn. Fork starts a new session from the current transcript. Checkpoint saves a
workspace snapshot; the checkpoint tools list, diff and rewind it. The native
apps use the same stream endpoint and have Stop turn, Fork and Checkpoint
buttons.

The page is token protected. Use a trusted network and a strong token.

## Run the model on the console

You need:

1. A jailbroken PS5 with `elfldr` on port 9021.
2. The release bundle and a `Qwen3.5-0.8B-Q4_K_M.gguf` model file.
3. About 532 MB for the model.

Copy the bundle and model to the console:

```text
/data/homebrew/PHAR00001/harness.elf
/data/homebrew/PHAR00001/models/Qwen3.5-0.8B-Q4_K_M.gguf
/data/ps5h-local.json
```

Start the payload:

```bash
printf 'file:/data/homebrew/PHAR00001/harness.elf?args=--config%%20/data/ps5h-local.json%%20--serve%%208787%%20--serve-token%%20<token>%%20--session%%20/data/homebrew/ps5h-chat.json\n' \
  | nc -w 60 <console-ip> 9021
```

Open the printed URL. On a console with no sandbox backend, the status line
shows `unsandboxed`. Approvals still apply. Shell stays off until you set
`--sandbox full-access --allow-unsandboxed-shell`.

The PS5 build also has save tools. They use a local Garlic SaveMgr at
`127.0.0.1:8082`. See [`docs/PS5-SAVES.md`](docs/PS5-SAVES.md).

## Build, test and release

```bash
make                  # host binary
make test             # host tests
make desktop-bundle   # native app
make release          # PS5 payload and release zip
make local-kit LOCAL_MODEL=/path/to/model.gguf
```

The host build links llama.cpp from `.deps/llama-host`. The PS5 build links
`.deps/llama-ps5`. Build notes are in [`docs/LOCAL-MODEL.md`](docs/LOCAL-MODEL.md)
and [`platform/ps5/BUILD.md`](platform/ps5/BUILD.md).

The Windows build runs in CI with MSYS2 and `-Werror`. The macOS and Linux desktop
bundles build with their native toolkits.

`make test` covers `POST /api/peers/ask` in `server_test` (validation, token
privacy, success, timeout clamp and peer failure), the shared peer/compute
picker helpers in `desktop_model_test`, and the PS5 controls browser test when
Node and Chrome are installed. The macOS `--control-test` and the Win32
`--controls-test` drive a loopback test peer through Compute **Auto (LAN pool)**
and Tools **Ask** in addition to the model and access controls. Run the Win32
control test on Windows or with `make win32-wine-test`.

## Documentation

- [`docs/PS5-UI.md`](docs/PS5-UI.md): screens, controller map and captured UI.
- [`docs/DESKTOP.md`](docs/DESKTOP.md): desktop build and packaging.
- [`docs/LOCAL-MODEL.md`](docs/LOCAL-MODEL.md): on-console model.
- [`docs/PEERS.md`](docs/PEERS.md): LAN peers and compute.
- [`docs/PS5-SAVES.md`](docs/PS5-SAVES.md): save workflow.
- [`docs/SECURITY.md`](docs/SECURITY.md): security model.
- [`docs/HERMES-PARITY.md`](docs/HERMES-PARITY.md): feature coverage.
- [`docs/RELEASE.md`](docs/RELEASE.md): release contents.

## License

MIT License. See [`LICENSE`](LICENSE).
