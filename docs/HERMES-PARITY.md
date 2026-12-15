# Feature coverage

This page compares PS5 Harness with the December 2026 Hermes Agent, Codex and
Claude Code desktop baselines. It is a coverage map. A row is **Covered** only
when a test fails if the feature is removed. **Fallback** means the environment
cannot run the upstream mechanism, so the harness uses a tested local mechanism
with the same user-visible outcome. **Different** means the harness deliberately
uses another design.

## Hermes Agent baseline

Target: Hermes Agent v1.0.2.

| Area | Hermes Agent v1.0.2 | PS5 Harness | State |
|---|---|---|---|
| Models | Any provider, routing, fallback and credential pools | OpenAI-compatible presets, local GGUF, peer compute with a single-route or automatic LAN pool failover, and runtime model, reply-budget and reasoning-effort changes from the PS5 page and the macOS, Windows and Linux windows | Different: one active cloud provider plus a LAN peer compute pool; no cloud credential pool or cloud fallback chain |
| Tools | Web search, terminal, files, memory, delegation, browser and image generation | `fs_*`, `shell`, `http_get`, `download`, recon, screen, peers, `delegate`, `swarm`, `skill`, `skill_save`, `memory`, endpoint and plugin tools, plus `web_search`, `browser_open`, `browser_find`, `browser_links`, `media_transcribe`, `media_vision`, `image_generate` and `speech_generate` | Covered; `media_tools_test` exercises the images and speech endpoints and write-root refusal |
| Shell access | Sandboxed terminal | Seatbelt on macOS, bubblewrap on Linux, permissions-only fallback on PS5 and Windows when explicitly enabled | Covered with fallback |
| Approvals | Approval policies and prompts | Manual, smart and never policies. Browser, native and terminal prompts. Timeout denies. | Covered on host |
| Sandbox modes | Read-only, workspace and full access | Read-only, workspace-write and full-access with OS enforcement where present; the macOS Access sheet, Windows Access window and PS5 access pill change the live mode through `/api/access`; permissions-only fallback is labelled `unsandboxed` | Covered on host |
| Network control | Policy and allow lists | Off by default outside full access. Domain allow and deny lists for shell, web, media and MCP HTTP. | Covered on host |
| Skills | `agentskills.io` format, self-created and self-improved | Local `SKILL.md` packs and six built-in packs; the gated `skill_save` tool creates a local skill or updates its instructions, keeps the old description when omitted, writes only `<skills_dir>/<name>/SKILL.md` with a size cap, refuses built-in names and symlink escapes, and is denied in read-only mode and removed in plan mode. Desktop stores skills under `~/.ps5h/skills` unless configured. | Covered; `skills_test`, `permissions_test`, `e2e_agent_test` and the Windows Wine suite cover create, update, immutability, containment, read-only denial and plan-mode removal |
| Persistent memory | `MEMORY.md`, `USER.md`, cross-session recall and providers | Bounded `MEMORY.md` and `USER.md`, read, search, append and replace, prompt injection, a bounded session archive and the read-only `memory_recall` tool | Covered; `memory_test` and `recall_test` cover writes, search, read-only denial, record replacement and pruning |
| Context files | `AGENTS.md`, `CLAUDE.md`, `.hermes.md`, `SOUL.md` | Root-to-cwd `.hermes.md`, `AGENTS.override.md`, `AGENTS.md`, `CLAUDE.md`, `SOUL.md` and `.cursorrules`, plus bounded cycle-safe `@imports`; 16 KiB per file and 32 KiB total | Covered; `context_test` covers nested files, imports, cycles and symlink escape |
| Checkpoints | Snapshot and rollback | `checkpoint_create`, `checkpoint_list`, `checkpoint_diff`, `checkpoint_rewind`; bounded snapshots under `.ps5h/checkpoints`; server create/list/diff/rewind endpoints | Covered |
| Scheduled tasks | Natural-language and cron jobs ([Claude Code scheduled tasks](https://code.claude.com/docs/en/scheduled-tasks)) | Bounded one-shot missions and lifecycle hooks; no always-on daemon by design | Different: this harness does not add a scheduler process; use cron or a launcher for recurring work |
| Subagents | Up to 10, isolated context, resume | `delegate` and `swarm`, depth 2, shared budget, bounded child store and `resume_id` | Covered; `subagent_test` resumes a transcript, checks profile binding, record replacement and the read-only fallback |
| Code execution | Sandboxed Python with tool RPC | `shell` can run Python inside the same permission gate | Different: no separate Python tool-RPC bridge |
| MCP | stdio and HTTP, filters, sampling | stdio and HTTP JSON-RPC, SSE responses, auth headers, session-id propagation, startup handshake, `tools/list`, `tools/call`, timeouts, allow and deny filters, sampling callback | Covered |
| Messaging | Telegram, Discord, Slack, WhatsApp, Signal and email; [Claude Code channels](https://code.claude.com/docs/en/channels) | Native desktop, console UI, token HTTP API and LAN peer turns; no chat-network bridge | Different: a chat bridge would add an always-on inbound listener, which this mission excludes |
| Web and browser | Search and browser automation | `web_search`, `browser_open`, `browser_find`, `browser_links` with URL policy, read guard and size caps | Covered |
| Voice, vision and media | Voice, image input, image generation, TTS | Browser dictation; `media_transcribe`, `media_vision`, `image_generate` and `speech_generate` with path guard, size caps and network gate | Covered. Codex documents [image generation](https://developers.openai.com/codex/cli/features) and [voice](https://learn.chatgpt.com/docs/features/voice); Claude Code documents [voice dictation](https://code.claude.com/docs/en/voice-dictation). Both output paths are local tools here |
| Provider routing | Sorting, allow and deny lists, fallback | One active cloud provider, plus peer compute (single peer or automatic LAN pool with failover) | Different: peer compute is the on-LAN fallback path |
| API and editor integration | OpenAI-compatible server and ACP | Token JSON API, OpenAI-compatible compute route, SSE chat stream and ACP v1 over stdio (`--acp`). New ACP sessions load the root-to-cwd project instructions; `session/load` reloads a saved session from the bounded archive, and `loadSession` is advertised only when that archive is available | Covered; `acp_test` covers initialize with and without an archive, `session/new` with an `AGENTS.md`, a reloaded turn with its saved history, streamed updates, read-only tool denial and the permission allow round trip |
| Plugins | Tools, hooks, providers, context engines and a catalog | C ABI tools from one directory; lifecycle hooks are config-level | Different: tools only for the plugin ABI |
| Desktop | Desktop app and web app | Native AppKit, Win32 and GTK3 apps; browser workspace | Covered |
| Always on | Login start, hot-add and restart recovery | No login start. The console payload is relaunched after a reboot. | Different: manual relaunch; no background daemon |
| Unique here | Cloud machines | Runs on a PS5 and shares a model over a LAN compute mesh | Different |

## Codex and Claude Code baseline

| Area | Codex / Claude Code | PS5 Harness | State |
|---|---|---|---|
| Project instructions | `AGENTS.md` chains, `CLAUDE.md` imports and scoped rules | Root-to-cwd files, `AGENTS.override.md`, bounded `@imports`, per-file and total caps | Covered; `context_test` covers a nested chain, an import and a cycle |
| Workspace access | Selected project folder with OS sandbox modes | `--workspace`, `PS5H_WORKSPACE`, canonical path guards and three sandbox modes | Covered on host |
| Shell and approvals | Sandboxed shell, approval policies and permission modes | `shell`, manual/smart/never approvals, browser/native/terminal prompts and fail-closed timeout | Covered on host |
| Network controls | Sandboxed network with rules | Network off by default, opt-in, domain allow and deny lists for shell, web, media and MCP HTTP | Covered on host |
| Checkpoints | Snapshot, diff, rewind and fork | Checkpoint tools and server endpoints; session fork endpoint and `ChatSession::fork()` | Covered |
| MCP | stdio, HTTP/SSE, auth and filters | stdio and HTTP/SSE, auth headers, session-id propagation, sampling and per-server allow/deny filters | Covered |
| Subagents | Isolated contexts, background runs and resume | `delegate` and `swarm` with a shared budget, bounded child store and `resume_id` | Covered; `subagent_test` resumes the same child id and checks profile binding |
| Turn control | Token streaming, interrupt and steering | SSE `/api/chat/stream`, cooperative cancel through `/api/chat/cancel`, browser Stop button, native Stop turn buttons and `DesktopClient::chat_stream` in the AppKit, Win32 and GTK3 apps | Covered |
| Sessions | Continue, resume by id, list, fork and search | CLI `--continue` reopens the newest archived session for the current directory and `--resume <id>` reopens one by id; both restore the saved turns and project instructions and write back to the same record. `--list-sessions` prints id, user turns, update time and directory newest first. The browser workspace and the AppKit and Win32 windows show the same rows in a left history column; clicking one reopens it with `/api/sessions/open`, the open row is highlighted, and the next turn is saved under that id. The server keeps a JSON session; `fork()` and `search()` exist | Covered; `e2e_agent_test` covers newest-for-cwd, multi-turn restore, resume-then-continue, listing order and fields, and unknown, deleted and corrupt ids; `server_test` covers `/api/sessions`, `/api/sessions/open` and a streamed turn after reopening; `desktop_sessions_test` covers the native list and reopen client path; `win32_history_test` covers the real Win32 listbox, selection, highlight and streamed write-back |
| Memory | Cross-session recall and topic files | Bounded `MEMORY.md` and `USER.md`, session search, bounded archive and `memory_recall` | Covered; `recall_test` covers archive search and read-only refusal |
| Hooks and automation | Lifecycle hooks, schedules and background jobs | Config-driven lifecycle hooks, one-shot missions and swarms; no scheduler daemon | Covered for hooks (`hooks_test`); schedules are Different by the no-always-on constraint |
| Model controls | Aliases, reasoning effort and fallback chains | Runtime model switch, reply budget and `reasoning_effort` through `/api/model`; token and step budgets; the macOS and Windows pickers share one list and payload helper; the macOS Custom endpoint sheet and the PS5 Model panel send the same full provider form, and the PS5 composer menus use the quick form | Different: no alias table or automatic fallback chain |
| Read and write reach | Project root with shell reach | Workspace tools plus sandboxed shell, workspace-write and full-access; the live Access switch changes the boundary without a restart | Covered on host |

## Permission layer

The permission layer is one `PermissionManager` shared by the agent, shell,
server and console. The agent checks it before every tool handler. A blocked
call returns `tool error: ...` to the model and never runs. The new web, media,
checkpoint and MCP paths use the same gate; they do not add a second policy.

| Requirement | Evidence | State |
|---|---|---|
| Read-only blocks a write inside the workspace | `permissions_test` runs a real `/bin/sh` write under the macOS Seatbelt profile; `Operation not permitted`, file absent | Covered on macOS |
| Read-only blocks a read outside the workspace | `permissions_test` reads a sibling secret; output is empty | Covered on macOS |
| Workspace-write permits an in-workspace write | `permissions_test` writes `inside.txt` through the shell and checks the bytes | Covered on macOS |
| Workspace-write blocks an outside write | `permissions_test` writes a sibling file; it is absent | Covered on macOS |
| Workspace-write blocks network when disabled | Shell preflight returns `network is disabled by the sandbox`; `curl` is not started | Covered on host |
| Full-access permits an outside write | `permissions_test` writes a sibling file and checks the bytes | Covered on macOS |
| Full-access permits network | `permissions_test` reaches a local HTTP server through the shell | Covered on host |
| Denied approval produces a tool error and no execution | Agent gate test resolves the broker as denied; handler count stays zero; model sees `tool error` | Covered on host |
| Timed-out approval produces a tool error and no execution | Broker timeout test; handler count stays zero; model sees `timed out` | Covered on host |
| Non-interactive run with approvals required denies | Agent gate test with `interactive=false`; handler count stays zero | Covered on host |
| Smart policy classifies commands | `ls` is allowed; `rm -rf` requires an approval | Covered on host |
| Approval state and resolution reach the UI | A live stub turn opened the browser modal for `fs_write`. Deny returned a tool error and left the file absent; approve wrote the file. `permissions_test` checks the pending `id`, `risky`, denial and timeout; `server_test` checks `/api/state.sandbox` and `/api/approval` | Covered on host |
| The mode and policy change at runtime | `POST /api/access` changes the shared policy object; `server_test` switches to read-only/manual, checks `/api/state`, refuses full-access without `confirm=true`, then switches and restores; `permissions_test` checks that a live mode change blocks and allows `fs_write`; `ps5_controls_browser_test` and the macOS `--control-test` use the real UI controls, including the full-access Allow path, and check the new state before they restore workspace-write; the shared Windows Access window state machine is driven headlessly by `desktop_model_test` on macOS, and the Windows `--controls-test` covers the same path in CI | Covered on host |
| Sandbox and policy are visible | `/api/state.sandbox`, native status line, console fields and browser status pill | Covered on host |
| Web, browser and media tools follow network policy | `permissions_test` denies `web_search`, `browser_open`, `browser_find`, `browser_links`, `media_transcribe`, `media_vision` and `image_generate` when network is off; `media_tools_test` checks the image write root and base64 path | Covered on host |
| Lifecycle hooks use the shell gate | `hooks_test` runs only when `authorize_tool("shell")` permits it; manual approvals without a prompt deny, network-off commands are refused and plan mode blocks every hook | Covered on host |
| Hooks fire on real agent events | `hooks_test` drives a tool-call round trip through `Agent` and checks `session_start`, `user_prompt`, `pre_tool`, `post_tool` and `stop` markers | Covered on host |
| Cross-session and child stores stay bounded | `recall_test` prunes records and refuses read-only writes; `subagent_test` checks read-only persistence refusal and profile binding; both stores use a dedicated `PathGuard` | Covered on host |
| ACP inherits the gate | `acp_test` sends a real read-only `memory` call (denied before the handler writes), then a manual approval round trip: `session/request_permission`, an `allow` response and the approved handler write | Covered on host |
| Checkpoint writes follow read/write policy | `permissions_test` denies `checkpoint_create` and `checkpoint_rewind` in read-only mode | Covered on host |
| Checkpoint paths stay inside the workspace | `checkpoint_test` rejects traversal ids and paths, caps files and bytes, and restores only guarded paths | Covered on host |
| Streaming and cancel do not bypass the gate | `server_test` runs a streamed turn through the same agent and permission manager, then cancels; `stream_test` covers split SSE chunks, tool calls and cancellation | Covered on host |
| macOS desktop smoke under read-only | `PS5Harness --smoke --sandbox read-only` prints `sandbox=read-only` | Covered on macOS |
| macOS desktop smoke under workspace-write | `PS5Harness --smoke --sandbox workspace-write` prints `sandbox=workspace-write` | Covered on macOS |
| PS5 degrades honestly | No OS backend; UI label says `unsandboxed`; approvals still gate destructive tools; shell needs `--allow-unsandboxed-shell`, and the selected mode still checks cwd and network | Code covered; hardware not run |
| Windows permissions-only fallback | `permissions_test` runs `echo fallback` through `_popen` with `--allow-unsandboxed-shell`; result says `sandbox=permissions-only` and `unsandboxed=true` | Windows CI |
| Linux bubblewrap | bwrap read-only and workspace-write profiles are implemented. A startup probe with the real mount and network set disables the backend when namespaces are refused | Ubuntu CI: real enforcement tests pass; no manual run |
| Linux permissions-only fallback | When bwrap is absent and `--allow-unsandboxed-shell` is set, `run_shell` uses `/bin/sh` and labels the result `permissions-only` | Code covered; no CI host without bwrap |

## Verification

The host suite is `make test`. It includes `stream_test`, `checkpoint_test`,
`web_tools_test`, `media_tools_test`, `mcp_test`, `permissions_test`,
`session_test`, `server_test`, `hooks_test`, `context_test`, `recall_test`,
`subagent_test` and `acp_test`. `mcp_test` exercises HTTP auth, a real
`Mcp-Session-Id` round trip, SSE tool results and sampling. `server_test` starts
a real loopback server and exercises SSE streaming, cancel, checkpoint
create/list/diff/rewind, session fork and session search. `hooks_test` drives
real lifecycle events through the permission layer. `context_test` covers the
root-to-cwd chain, imports, cycles and symlink escape. `recall_test` covers the
bounded archive, literal recall, reload, record replacement and read-only
refusal.
`subagent_test` resumes a child, checks record replacement and the read-only
fallback. `acp_test` covers initialize with
and without an archive, `session/new` loading an `AGENTS.md`, reloading a saved
session with its history, streamed prompt updates, a tool call denied by
read-only mode and the `session/request_permission` allow round trip.
`stream_test` checks that a direct provider request carries
`reasoning_effort` and the on-device model request does not. `server_test`
rejects an unknown effort value and checks the saved provider state.
`desktop_sessions_test` applies a model, reply budget and effort through
`DesktopClient::apply_model`, the same call the macOS and Windows pickers use.
`desktop_model_test` checks the shared picker rows and payloads against a
fixture and against a live backend, including the same-endpoint and
cross-endpoint forms and the workspace relaunch and rollback. `ps5h-desktop-test
--control-test` starts a real backend and drives the macOS Model, Effort and
Reasoning pickers and the Open folder button; it checks `/api/state` and
`/api/sessions` after the model apply, the workspace restart, and a
failed-folder rollback. On Windows, `ps5h-desktop-controls --controls-test`
creates the real window and moves the real comboboxes and Open folder button
through the same `WM_COMMAND` handlers, then checks `/api/state` and the
session rows. `ps5_controls_browser_test` drives the real PS5 page with a
simulated DualSense through the Model panel, the composer Reasoning menu and
L1/R1 panel cycling, and checks the cloud request carries the chosen effort
while the on-device request omits it. `e2e_agent_test` runs the built binary for `--continue`,
`--resume` and `--list-sessions`: it checks newest-for-cwd selection, multi-turn history, the
resume-then-continue union, listing order with the directory and turn count,
and non-zero exits for unknown, deleted and corrupt ids. `server_test` lists a
seeded record through `/api/sessions`, reopens it through `/api/sessions/open`,
checks the unknown-id failure, then streams a turn and checks the same id gains
a user turn. `desktop_sessions_test` seeds two records, lists them through
`DesktopClient::sessions`, reopens one through `DesktopClient::open_session`,
checks the active row and the unknown-id error. `win32_history_test` creates
the real owner-drawn Win32 listbox, seeds two records, sends the real
`LBN_SELCHANGE`, checks the painted row and the active highlight, reopens the
transcript and streams a follow-up turn that must stay on the same id. It runs
in the Windows CI job and skips on hosts without Win32.

Local gate on 2026-12-14: `make clean && make -j4 test` passed, including the
new CLI resume and listing tests; the resume tests failed against the saved
pre-change binary with `unknown option: --continue`; `--list-sessions` printed
two seeded records newest first with id, user turns, UTC update time and
directory; the browser page showed both rows with `1 turn` and opened one
through `/api/sessions/open` with a 200 reply and the restored transcript; the
macOS app window showed two seeded rows with their ids, turn counts, UTC times
and directories, and `--open` restored one transcript and highlighted its row;
a real `./build/harness --acp` initialize request returned the v1 capability
object; `make desktop-bundle` and `PS5Harness --smoke` passed in
workspace-write; `ps5h-desktop-test --control-test` reported `macos controls:
ok`; `ps5_controls_browser_test` reported `ps5 controls: ok cloud=high
local=absent`; both ran inside `make -j4 test`; the PS5 package build produced
a 22,413,248-byte `eboot.bin`; and the changed sources and tests passed macOS
and MinGW `-Werror` checks, including the Win32 window source.
`make win32-wine-test` cross-builds the Windows backend, production desktop
app, desktop controls app, `harness_e2e`, `mcp_fixture` and every Windows test
executable from the current tree in a fresh temporary directory with MinGW
`-Werror`, then runs the full 36-check Wine suite. The checks cover the Windows
`make test` executables, including the Windows-only `win32_history_test` and
`e2e_agent_test`, plus `--controls-test`, `--text-roundtrip` and `--smoke`.
The last run passed all 36 checks under Wine 11 and printed `win32 wine test:
ok`: `win32 history: ok rows=2 opened=sess-win-newer turns=2 painted=1`,
`windows controls: ok model=gpt-4o large=65536/1048576/xhigh
small=1024/32768/low folder=ws2 rollback=1 access=full`, `windows text
roundtrip: ok`, `desktop smoke: ok` and `e2e provider tests passed`, with the
controls backend logging `access: sandbox=full-access approvals=manual` and
then `sandbox=workspace-write approvals=never`. The target also honors
`PS5H_WIN_CXX`, `PS5H_WIN_PREFIX`, `WINE` and `WINEPREFIX`, cleans up
test-created Wine prefix temp state, and exits non-zero with the failing test
name and output.

The PS5 package build is:

```bash
PS5_PAYLOAD_SDK="$PWD/.deps/ps5-payload-sdk" \
  LLVM_CONFIG=/opt/homebrew/opt/llvm/bin/llvm-config \
  make -B -C platform/ps5 -j4
```

The desktop bundle is `make desktop-bundle`. Windows CI builds the Win32 app
with MinGW and runs the staged smoke. Ubuntu CI builds the GTK3 app and runs the
real bubblewrap enforcement tests. The native apps stream through
`DesktopClient::chat_stream`; the macOS bundle smoke starts the same client and
backend, but the streamed text was not viewed by a person.

## Not exercised

These paths were not run in this work:

- A physical PS5, including the packaged title launch.
- A physical controller or console microphone.
- A person operating the Windows desktop window. CI builds the bundle and
  runs the staged smoke; the native window was not opened by a person.
- The native macOS `NSOpenPanel` itself. The Open folder control, backend
  restart and rollback are automated; the test supplies the folder path instead
  of clicking the system panel.
- A live macOS or Linux desktop approval dialog with a person at the keyboard.
- A person clicking the browser approval buttons. The live modal and the
  approve/deny API path were tested.
- A LAN peer turn between two physical machines. Windows CI runs a two-node
  loopback peer test with network enabled.
- A real ACP editor client. `acp_test` drives the same JSON-RPC handler over a
  captured writer, and a `--acp` initialize smoke ran through the real stdio
  loop. No editor client has attached on this machine.
- A recurring scheduler or chat-network inbound bridge. These are deliberately
  not implemented because they require always-on background work.

The host suite, macOS bundle smoke runs in both modes, and the PS5 package build
are separate checks. Run `make test`, `PS5Harness --smoke` and the PS5 build
command before a release.
