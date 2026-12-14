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
| Models | Any provider, routing, fallback and credential pools | OpenAI-compatible presets, local GGUF and peer compute fallback | Fallback: one active provider plus peer compute; no credential pool |
| Tools | Web search, terminal, files, memory, delegation, browser and image generation | `fs_*`, `shell`, `http_get`, `download`, recon, screen, peers, `delegate`, `swarm`, `skill`, `memory`, endpoint and plugin tools, plus `web_search`, `browser_open`, `browser_find`, `browser_links`, `media_transcribe` and `media_vision` | Covered for the requested tool set; image generation is not exposed |
| Shell access | Sandboxed terminal | Seatbelt on macOS, bubblewrap on Linux, permissions-only fallback on PS5 and Windows when explicitly enabled | Covered with fallback |
| Approvals | Approval policies and prompts | Manual, smart and never policies. Browser, native and terminal prompts. Timeout denies. | Covered on host |
| Sandbox modes | Read-only, workspace and full access | Read-only, workspace-write and full-access with OS enforcement where present; permissions-only fallback is labelled `unsandboxed` | Covered on host |
| Network control | Policy and allow lists | Off by default outside full access. Domain allow and deny lists for shell, web, media and MCP HTTP. | Covered on host |
| Skills | `agentskills.io` format, self-created and self-improved | Local `SKILL.md` packs and six built-in packs | Fallback: packs are loaded from disk; the agent cannot create or improve one |
| Persistent memory | `MEMORY.md`, `USER.md`, cross-session recall and providers | Bounded `MEMORY.md` and `USER.md`, read, search, append and replace, prompt injection, plus session search | Fallback: no cross-session recall provider |
| Context files | `AGENTS.md`, `CLAUDE.md`, `.hermes.md`, `SOUL.md` | Root `.hermes.md`, `AGENTS.override.md`, `AGENTS.md`, `CLAUDE.md`, `SOUL.md` and `.cursorrules`, capped at 16 KiB per file and 32 KiB total | Fallback: root files only, no nested import chain |
| Checkpoints | Snapshot and rollback | `checkpoint_create`, `checkpoint_list`, `checkpoint_diff`, `checkpoint_rewind`; bounded snapshots under `.ps5h/checkpoints`; server create/list/diff/rewind endpoints | Covered |
| Scheduled tasks | Natural-language and cron jobs | One-shot missions | Fallback: missions run once; no cron scheduler |
| Subagents | Up to 10, isolated context, resume | `delegate` and `swarm`, depth 2, shared budget | Fallback: no child resume |
| Code execution | Sandboxed Python with tool RPC | `shell` can run Python inside the same permission gate | Fallback: no separate Python tool-RPC bridge |
| MCP | stdio and HTTP, filters, sampling | stdio and HTTP JSON-RPC, SSE responses, auth headers, startup handshake, `tools/list`, `tools/call`, timeouts, allow and deny filters, sampling callback | Covered |
| Messaging | Telegram, Discord, Slack, WhatsApp, Signal and email | Native desktop, console UI and token HTTP API | Fallback: no chat-network bridge |
| Web and browser | Search and browser automation | `web_search`, `browser_open`, `browser_find`, `browser_links` with URL policy, read guard and size caps | Covered |
| Voice, vision and media | Voice, image input, image generation, TTS | Browser dictation; `media_transcribe` and `media_vision` with path guard, size caps and network gate | Covered for voice and vision input; no image generation or TTS |
| Provider routing | Sorting, allow and deny lists, fallback | One active provider, plus peer compute | Fallback: peer compute is the fallback path |
| API and editor integration | OpenAI-compatible server and ACP | Token JSON API, OpenAI-compatible compute route, SSE chat stream | Fallback: no ACP editor bridge |
| Plugins | Tools, hooks, providers, context engines and a catalog | C ABI tools from one directory | Fallback: tools only |
| Desktop | Desktop app and web app | Native AppKit, Win32 and GTK3 apps; browser workspace | Covered |
| Always on | Login start, hot-add and restart recovery | No login start. The console payload is relaunched after a reboot. | Fallback: manual relaunch |
| Unique here | Cloud machines | Runs on a PS5 and shares a model over a LAN compute mesh | Different |

## Codex and Claude Code baseline

| Area | Codex / Claude Code | PS5 Harness | State |
|---|---|---|---|
| Project instructions | `AGENTS.md` chains, `CLAUDE.md` imports and scoped rules | Root files with per-file and total caps | Fallback: root files only |
| Workspace access | Selected project folder with OS sandbox modes | `--workspace`, `PS5H_WORKSPACE`, canonical path guards and three sandbox modes | Covered on host |
| Shell and approvals | Sandboxed shell, approval policies and permission modes | `shell`, manual/smart/never approvals, browser/native/terminal prompts and fail-closed timeout | Covered on host |
| Network controls | Sandboxed network with rules | Network off by default, opt-in, domain allow and deny lists for shell, web, media and MCP HTTP | Covered on host |
| Checkpoints | Snapshot, diff, rewind and fork | Checkpoint tools and server endpoints; session fork endpoint and `ChatSession::fork()` | Covered |
| MCP | stdio, HTTP/SSE, auth and filters | stdio and HTTP/SSE, auth headers, sampling and per-server allow/deny filters | Covered |
| Subagents | Isolated contexts, background runs and resume | `delegate` and `swarm` with a shared budget | Fallback: no child resume |
| Turn control | Token streaming, interrupt and steering | SSE `/api/chat/stream`, cooperative cancel through `/api/chat/cancel`, browser Stop button, native Stop turn buttons and `DesktopClient::chat_stream` in the AppKit, Win32 and GTK3 apps | Covered |
| Sessions | Continue, resume by id, fork and search | Persisted JSON session, auto-resume, `fork()` and `search()`; server fork and search endpoints | Covered |
| Memory | Cross-session recall and topic files | Bounded `MEMORY.md` and `USER.md`, plus session search | Fallback: no cross-session recall provider |
| Hooks and automation | Lifecycle hooks, schedules and background jobs | One-shot missions and swarms | Fallback: no lifecycle hook bus |
| Model controls | Aliases, reasoning effort and fallback chains | Runtime model switch, token and step budgets | Fallback: no alias table or fallback chain |
| Read and write reach | Project root with shell reach | Workspace tools plus sandboxed shell, workspace-write and full-access | Covered on host |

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
| Sandbox and policy are visible | `/api/state.sandbox`, native status line, console fields and browser status pill | Covered on host |
| Web, browser and media tools follow network policy | `permissions_test` denies `web_search`, `browser_open`, `browser_find`, `browser_links`, `media_transcribe` and `media_vision` when network is off | Covered on host |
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
`session_test` and `server_test`. The server test starts a real loopback server
and exercises SSE streaming, cancel, checkpoint create/list/diff/rewind, session
fork and session search.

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
- A live macOS or Linux desktop approval dialog with a person at the keyboard.
- A person clicking the browser approval buttons. The live modal and the
  approve/deny API path were tested.
- A LAN peer turn between two physical machines. Windows CI runs a two-node
  loopback peer test with network enabled.
- An MCP HTTP server that returns a session id in a response header. The HTTP
  client does not expose response headers, so the transport does not send
  `Mcp-Session-Id` back. Servers that do not require it work; this is a known
  transport limit, not a permission bypass.

The host suite, macOS bundle smoke runs in both modes, and the PS5 package build
are separate checks. Run `make test`, `PS5Harness --smoke` and the PS5 build
command before a release.
