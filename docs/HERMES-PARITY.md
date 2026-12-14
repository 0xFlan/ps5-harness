# Hermes Agent parity

Target: `NousResearch/hermes-agent` v1.0.2, released 10 December 2026. This is
the latest stable release. The feature list comes from the official features
overview and the v1.0.0 "Olympus" release notes. Sources are at the end.

This page is a gap map, not a claim of parity. It records what this harness has
and what it does not, so each change has a target. A row marked **partial** is
not as good as Hermes yet.

| Area | Hermes Agent v1.0.2 | PS5 Harness | State |
|---|---|---|---|
| Models | Any provider, routing, fallback, credential pools | OpenAI-compatible presets (including Hermes 4.3), local GGUF, peer compute fallback | Partial |
| Tools | Web search, terminal, files, memory, delegation, browser, image generation | `fs_*`, `http_get`, `download`, recon, screen, peers, `delegate`, `swarm`, `skill`, `memory`, endpoint and plugin tools. No shell by design. No web search or browser. | Partial |
| Skills | `agentskills.io` format, self-created and self-improved during use | Local `SKILL.md` packs and six built-in packs; the agent cannot create or improve one | Partial |
| Persistent memory | `MEMORY.md` and `USER.md`, bounded, cross-session recall, external memory providers | `MEMORY.md` and `USER.md`, a `memory` tool with read, search, append and replace, prompt injection, bounded writes. No recall over past sessions and no providers. | Partial |
| Context files | Discovers `AGENTS.md`, `CLAUDE.md`, `.hermes.md`, `SOUL.md` | None | Missing |
| Checkpoints | Snapshots the working directory and supports rollback | None | Missing |
| Scheduled tasks | Natural language and cron jobs, pause, resume, delivery | One-shot missions only | Missing |
| Subagents | Up to 10, isolated context and terminal, resume after a crash | `delegate` and `swarm`, depth 2, shared budget, no resume | Partial |
| Code execution | Sandboxed Python that calls tools over RPC | None | Missing |
| MCP | stdio and HTTP servers, tool filters, sampling | stdio servers, startup handshake, `tools/list`, `tools/call`, per-server timeouts, plan-mode exclusion (servers are not started; the only tool gate). No HTTP transport, filters or sampling. | Covered (stdio) |
| Messaging | Telegram, Discord, Slack, WhatsApp, Signal, email and more | Native desktop, console UI and token HTTP API only | Missing |
| Web and browser | Web search and browser automation with several backends | `http_get` and `download` only | Partial |
| Voice, vision, image, TTS | Voice mode, wake word, image input, image generation, ten TTS providers | None | Missing |
| Provider routing | Sorting, allow and deny lists, fallback providers | One active provider, plus the peer compute route | Partial |
| API server and ACP | OpenAI-compatible server and editor integration | Token JSON API, PS5 workspace, OpenAI-compatible compute route only | Partial |
| Plugins | Tools, hooks, memory providers and context engines; about 2,900 catalog entries | C ABI `.so` tools loaded from one directory; no catalog | Partial |
| Desktop | Desktop app and Webapp | Native AppKit, Win32 and GTK3 apps, with no browser engine | Different |
| Always on | Starts at login, hot-adds channels, resumes work after a restart | No login start and no restart recovery | Missing |
| Unique here | Cloud machines | Runs on a PS5 and shares a model over a LAN compute mesh | Different |

## Order of work

The next changes, in order of value for this codebase:

1. Memory recall: a bounded search over recent sessions, with a summary in the
   prompt. The files already support a literal search.
2. MCP HTTP transport and per-server tool filters. The stdio path is done.
3. Context files: load `AGENTS.md` and `CLAUDE.md` from the workspace root,
   with a size cap and the same "context, not instructions" rule as memory.
4. Scheduled tasks: reuse missions, add a timer and a persisted job list.
5. Subagent resume: persist a child transcript and continue it after a restart.
6. Messaging: start with one platform, because each one needs an account and a
   long-running gateway.
7. Browser, voice, vision, image and TTS: these need a browser engine or media
   services, so they come after the text path is at parity.

## Verification rule

Each row moves to **covered** only with a test that fails when the feature is
removed, and, where a service is involved, one real run against that service.
Until then the row stays partial or missing.

## Sources

- Features overview: <https://hermes-agent.nousresearch.com/docs/user-guide/features/overview>
- v1.0.0 release notes: <https://github.com/NousResearch/hermes-agent/releases/tag/v1.0.0>
- v1.0.2 release: <https://github.com/NousResearch/hermes-agent/releases/tag/v1.0.2>
