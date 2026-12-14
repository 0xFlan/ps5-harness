# Feature coverage

This page compares PS5 Harness with the December 2026 Hermes Agent, Codex and
Claude Code desktop baselines. It is a gap map, not a claim of full parity. A
row is **Covered** only when a test fails if the feature is removed.

## Hermes Agent baseline

Target: Hermes Agent v1.0.2.

| Area | Hermes Agent v1.0.2 | PS5 Harness | State |
|---|---|---|---|
| Models | Any provider, routing, fallback and credential pools | OpenAI-compatible presets, local GGUF and peer compute fallback | Partial |
| Tools | Web search, terminal, files, memory, delegation, browser and image generation | `fs_*`, `shell`, `http_get`, `download`, recon, screen, peers, `delegate`, `swarm`, `skill`, `memory`, endpoint and plugin tools. No web search or browser automation. | Partial |
| Shell access | Sandboxed terminal | Seatbelt on macOS, bubblewrap on Linux, explicit PS5 opt-in, Windows refusal path | Partial |
| Approvals | Approval policies and prompts | Manual, smart and never policies. Browser, native and terminal prompts. Timeout denies. | Covered on host |
| Sandbox modes | Read-only, workspace and full access | Read-only, workspace-write and full-access with OS enforcement where present | Covered on host |
| Network control | Policy and allow lists | Off by default outside full access. Domain allow and deny lists for shell. | Covered on host |
| Skills | `agentskills.io` format, self-created and self-improved | Local `SKILL.md` packs and six built-in packs. The agent cannot create or improve one. | Partial |
| Persistent memory | `MEMORY.md`, `USER.md`, cross-session recall and providers | Bounded `MEMORY.md` and `USER.md`, read, search, append and replace, prompt injection. No recall over past sessions. | Partial |
| Context files | `AGENTS.md`, `CLAUDE.md`, `.hermes.md`, `SOUL.md` | Root `.hermes.md`, `AGENTS.override.md`, `AGENTS.md`, `CLAUDE.md`, `SOUL.md` and `.cursorrules`, capped at 16 KiB per file and 32 KiB total. | Partial |
| Checkpoints | Snapshot and rollback | None | Missing |
| Scheduled tasks | Natural-language and cron jobs | One-shot missions | Missing |
| Subagents | Up to 10, isolated context, resume | `delegate` and `swarm`, depth 2, shared budget, no resume | Partial |
| Code execution | Sandboxed Python with tool RPC | None | Missing |
| MCP | stdio and HTTP, filters, sampling | stdio, startup handshake, `tools/list`, `tools/call`, timeouts, allow and deny filters. No HTTP or sampling. | Partial |
| Messaging | Telegram, Discord, Slack, WhatsApp, Signal and email | Native desktop, console UI and token HTTP API | Missing |
| Web and browser | Search and browser automation | `http_get` and `download` | Partial |
| Voice, vision and media | Voice, image input, image generation, TTS | None | Missing |
| Provider routing | Sorting, allow and deny lists, fallback | One active provider, plus peer compute | Partial |
| API and editor integration | OpenAI-compatible server and ACP | Token JSON API and OpenAI-compatible compute route | Partial |
| Plugins | Tools, hooks, providers, context engines and a catalog | C ABI tools from one directory | Partial |
| Desktop | Desktop app and web app | Native AppKit, Win32 and GTK3 apps | Different |
| Always on | Login start, hot-add and restart recovery | No login start. The console payload is relaunched after a reboot. | Missing |
| Unique here | Cloud machines | Runs on a PS5 and shares a model over a LAN compute mesh | Different |

## Codex and Claude Code baseline

| Area | Codex / Claude Code | PS5 Harness | State |
|---|---|---|---|
| Project instructions | `AGENTS.md` chains, `CLAUDE.md` imports and scoped rules | Root files with per-file and total caps | Partial |
| Workspace access | Selected project folder with OS sandbox modes | `--workspace`, `PS5H_WORKSPACE`, canonical path guards and three sandbox modes | Covered on host |
| Shell and approvals | Sandboxed shell, approval policies and permission modes | `shell`, manual/smart/never approvals, browser/native/terminal prompts and fail-closed timeout | Covered on host |
| Network controls | Sandboxed network with rules | Network off by default, opt-in, domain allow and deny lists for shell | Covered on host |
| Checkpoints | Snapshot, diff, rewind and fork | None | Missing |
| MCP | stdio, HTTP/SSE, auth and filters | stdio and per-server allow/deny filters | Partial |
| Subagents | Isolated contexts, background runs and resume | `delegate` and `swarm` with a shared budget | Partial |
| Turn control | Token streaming, interrupt and steering | One turn at a time, polling activity, no streaming or interrupt endpoint | Missing |
| Sessions | Continue, resume by id, fork and search | One persisted JSON session per process, auto-resume at the same path | Partial |
| Memory | Cross-session recall and topic files | Bounded `MEMORY.md` and `USER.md` | Partial |
| Hooks and automation | Lifecycle hooks, schedules and background jobs | One-shot missions and swarms | Missing |
| Model controls | Aliases, reasoning effort and fallback chains | Runtime model switch, token and step budgets | Partial |
| Read and write reach | Project root with shell reach | Workspace tools plus sandboxed shell, workspace-write and full-access | Covered on host |

## Permission layer

The permission layer is one `PermissionManager` shared by the agent, shell,
server and console. The agent checks it before every tool handler. A blocked
call returns `tool error: ...` to the model and never runs.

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
| macOS desktop smoke under read-only | `PS5Harness --smoke --sandbox read-only` prints `sandbox=read-only` | Covered on macOS |
| macOS desktop smoke under workspace-write | `PS5Harness --smoke --sandbox workspace-write` prints `sandbox=workspace-write` | Covered on macOS |
| PS5 degrades honestly | No OS backend; UI label says `unsandboxed`; approvals still gate destructive tools; shell needs `--sandbox full-access --allow-unsandboxed-shell` | Code covered; hardware not run |
| Windows refusal path | `shell` returns a clear error; no restricted-token sandbox is implemented. Windows CI builds the desktop bundle, runs the console tests and a staged desktop smoke | Windows CI; native window not opened by a person |
| Linux bubblewrap | bwrap read-only and workspace-write profiles are implemented. A startup probe with the real mount and network set disables the backend when namespaces are refused | Ubuntu CI: real enforcement tests pass; no manual run |

## Next gaps

1. Turn streaming, interrupt and steering.
2. Checkpoints, diff and rewind.
3. Session fork, search and child resume.
4. MCP HTTP transport, auth and sampling.
5. Scheduled jobs and login start.
6. Web search and browser tools.
7. Voice, vision and image generation.
8. Windows restricted-token or job-object shell sandbox.
9. Linux Landlock and seccomp fallback when bubblewrap is absent.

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

The host suite, macOS bundle smoke runs in both modes, and the PS5 package build
are separate checks. Run `make test`, `PS5Harness --smoke` and the PS5 build
command before a release.
