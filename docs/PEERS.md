# Sessions on other machines (LAN mesh)

A `--serve` harness is a **node**. Nodes on the same local network can list each
other and hand a task to each other. Each node keeps its own model, tools, roots,
URL policy and token. A peer does not get a shell, a file share or a token.

This is how the console drives another session, and how another session drives
the console. The console agent can ask the session on a Mac to inspect a file
that is not on the console. The Mac session can ask the console agent to list
`/data/homebrew`. Both answers come back as text in the calling turn.

A peer runs a full agent turn, so it can use every tool it has, including its
own `screen_*` tools. One session can therefore ask another session to operate
that machine's harness screen: press buttons, fill a field, run a checked flow.
The tools act on the peer's machine, not on the caller's.

## What you need

- Two or more harness processes started with `--serve` on the same LAN.
- A TCP path between them. The default port is 8787.
- The serve token of each node. The token is the only credential.
- One entry in each node's config for every node it may call.

The harness also needs `--serve` on the node that receives a task. A plain
command-line run can call peers with `peer_ask`, but nothing can call it back.

## Supported machines

| Machine | State |
|---|---|
| PlayStation 5 (payload) | Supported. Same code and build as the console release. |
| macOS | Supported. Built and tested on this host. |
| Linux (x86_64 or ARM) | Supported. Built and tested on the CI runner. |
| Windows 10/11 (x64) | Supported. Built with MinGW-w64 and verified on the `windows-latest` CI runner, including a two-node loopback turn. |

The Windows build is native: it uses Winsock and `WSAPoll`, not Cygwin or a
POSIX emulation layer. Build it from the MSYS2 MINGW64 shell with `make`.

## Set up three machines

Give each node a short name and the same discovery port. Put the peers each node
may call in its config.

**Console** (`/data/ps5h-config.json`):

```json
{
  "node_name": "livingroom-ps5",
  "peer_turns": true,
  "peers": [
    {"name": "mac", "url": "http://192.168.4.26:8787", "token": "<mac token>"},
    {"name": "linux", "url": "http://192.168.4.31:8787", "token": "<linux token>"}
  ]
}
```

**Mac** (`mac-mesh.json`):

```json
{
  "node_name": "mac",
  "peer_turns": true,
  "peers": [
    {"name": "ps5", "url": "http://192.168.4.100:8787", "token": "<ps5 token>"}
  ]
}
```

**Linux** (`linux-mesh.json`):

```json
{
  "node_name": "linux",
  "peer_turns": true,
  "peers": [
    {"name": "ps5", "url": "http://192.168.4.100:8787", "token": "<ps5 token>"}
  ]
}
```

**Windows** (`C:\ps5h\windows-mesh.json`):

```json
{
  "node_name": "windows-pc",
  "peer_turns": true,
  "allowed_roots": ["C:/Users/you/ps5h"],
  "read_roots": ["C:/Users/you/ps5h"],
  "peers": [
    {"name": "ps5", "url": "http://192.168.4.100:8787", "token": "<ps5 token>"}
  ]
}
```

Start each node with its own token. The token must have at least 16 characters.

```bash
# Console
./harness.elf --config /data/ps5h-config.json --serve 8787 \
  --serve-token <ps5 token> --session /data/homebrew/ps5h-chat.json

# Mac
./build/harness --config mac-mesh.json --serve 8787 \
  --serve-token <mac token> --session ~/ps5h-session.json

# Linux
./build/harness --config linux-mesh.json --serve 8787 \
  --serve-token <linux token> --session ~/ps5h-session.json

# Windows (PowerShell)
.\build\harness.exe --config C:\ps5h\windows-mesh.json --serve 8787 `
  --serve-token <windows token> --session C:\ps5h\session.json
```

On Windows, allow inbound TCP 8787 on the private network. The node reports
`"platform": "windows"` in `/api/node` and in `peer_list`.

Use a different port on a machine that already runs a harness. The URL in a peer
entry must match the port that node serves.

## Check and use the mesh

List the peers from the command line. This starts no listener and uses no model.

```bash
./build/harness --config mac-mesh.json --call peer_list
```

The answer has `self`, `count` and one row per peer:

```json
{
  "ok": true,
  "self": {"name": "mac", "platform": "macos", "role": "session"},
  "count": 1,
  "peers": [
    {"name": "ps5", "origin": "http://192.168.4.100:8787",
     "reachable": true, "platform": "ps5", "build": "0.1.0-...",
     "busy": false, "error": ""}
  ]
}
```

Hand a task to another session:

```bash
./build/harness --config mac-mesh.json --network --call peer_ask \
  --args '{"peer":"ps5","task":"List /data/homebrew and report the file count."}'
```

`peer_ask` is a network tool. Add `--network` when the node runs in
`workspace-write` or `read-only`, because network is off by default in those
modes. The receiving node also needs `--network` if its task uses network tools.

Inside a chat, the model can call the same tools. Ask it to "list the peer
sessions, then ask the console session how many files are in /data/homebrew".
The model calls `peer_list` and then `peer_ask`.

In the native desktop app, open **Tools**. The **Peer sessions** section shows
each peer, its platform, model and state. **Check now** probes every peer. The
peer picker, task field and **Ask** button send one task to that peer through
`POST /api/peers/ask`; the answer appears below the controls. The PS5 browser
workspace has the same **Peers** controls under **Tools**. In the Compute panel,
**Auto (LAN pool)** stays visible whenever a peer link is configured and is
disabled until a shared compute peer answers its probe; **Use** / **Use
selected** activates Auto or a ready peer, and **Stop** returns to the
configured provider.

## Find nodes with a broadcast

`peer_discover` sends the harness query with UDP and listens for answers:

```bash
./build/harness --call peer_discover --args '{"timeout_ms":1500}'
```

It returns candidates with `node`, `platform`, `build`, `urls` and `addresses`.
A discovery answer has no token. It is a hint, not a trust decision. A node
joins the mesh only when you add its URL and token to the config.

## Config reference

| Key | Type | Meaning |
|---|---|---|
| `node_name` | string | The name this node reports. 1..40 letters, digits, `.`, `_` or `-`. Default: the host name, or `ps5` on the console. |
| `peers` | array | Links this node may call. Up to 64. |
| `peers[].name` | string | Local label for the peer. Unique in one config. |
| `peers[].url` | string | Peer origin: `http://<private-ip>:<port>` or `https://<host>[:<port>]`. No path. |
| `peers[].token` | string | The peer's serve token, 16..512 characters. |
| `peer_turns` | boolean | When false, other nodes can see this node but `POST /api/peer/ask` returns 403. Default: true. |
| `share_compute` | boolean | Offer this node's on-device model to linked peers. Needs `model.local = true`. Default: false. |
| `compute_peer` | string | Start this node's model calls through a named peer's shared compute, or `auto` for the LAN compute pool. |

The `url` rule is strict. `https` accepts any host. `http` accepts only
`localhost`, a loopback address, or a private IPv4 address, and it needs an
explicit port. A path, query, fragment or user info is refused. The reason is
simple: a bearer token must not cross the public internet in cleartext.

## Flags

| Flag | Effect |
|---|---|
| `--node <name>` | Sets the node name. |
| `--peer <name=url>` | Adds or replaces one peer for this run. |
| `--peer-token <name=token>` | Sets the token for a `--peer` link. Prefer the config file: a command-line token is visible to other local processes. |
| `--no-peer-turns` | Refuses remote turns. Peers can still probe this node. |
| `--share-compute` | Offers the on-device model. Needs `--local-model`; provider keys are never shared. |
| `--compute-peer <name|auto>` | Routes model calls through one configured peer, or `auto` to try all reachable peers that share compute. |

Flags override a config entry with the same name. The token stays in the config
when you only change the URL with `--peer`.

## HTTP API

Every `/api/` route needs `Authorization: Bearer <serve token>`.

| Route | Method | Purpose |
|---|---|---|
| `/api/node` | GET | This node's identity: `node`, `platform`, `build`, `model`, `busy`, `compute`, `compute_model`, `compute_busy`, `tools`, `messages`, `peers`, `peer_turns`, `urls`. |
| `/api/peers` | GET | The peer table with the last liveness result. No tokens. |
| `/api/peers` | POST | Add or replace a peer: `{"name","url","token"}`. |
| `/api/peers?name=<name>` | DELETE | Remove a peer. |
| `/api/peers/probe` | POST | Probe every peer now and return the table. |
| `/api/peers/ask` | POST | Ask one configured, named peer to run a task here: `{"peer":"name","task":"...","timeout_seconds":120}`. `peer` cannot be `auto`; `task` is 1..16000 bytes; a huge timeout clamps to the protocol ceiling. Returns 200 with `answer`, `usage`, `steps` and `elapsed_ms`, 400/404 for bad input or an unknown peer, or 502 with `ok:false` when the peer fails. Tokens never appear in the reply. |
| `/api/peer/ask` | POST | Run one turn here: `{"task":"...","timeout_seconds":120}`. Refuses with 409 when a turn is already running. |
| `/api/compute` | GET | This node's compute offer: `enabled`, `available`, `model`, `context`, `busy`, `route`. |
| `/api/compute/use` | POST | Route this node through a peer: `{"peer":"name"}`, or `{"peer":"auto"}` for the automatic pool. The URL and token come from the existing links. |
| `/api/compute/off` | POST | Return to the configured provider. |
| `/api/compute/v1/chat/completions` | POST | Raw OpenAI-compatible completion through the local model. Token-gated and available only with `--share-compute`. |

`/.well-known/ps5h` (public) and the UDP answer also carry `node`, `platform`,
`peers` and `peer_turns`, so discovery can name a node before you trust it.

## Tools

| Tool | What it does |
|---|---|
| `peer_list` | Probes every configured peer and returns the table. |
| `peer_ask` | Sends a task to one peer and returns its answer, usage and steps. |
| `peer_discover` | Broadcasts a discovery query and returns candidates. |

`peer_ask` is a mutating tool: it makes another session act on its machine. With
`--plan` it is removed from the registry with the other write tools. `peer_list`
and `peer_discover` stay, because they only read.

## Share compute

`--local-model --share-compute` makes a node's on-device model available to its
linked peers. The peer table gains `compute` and `compute_model`; the Compute
panel in the workspace lists those peers. Selecting one changes this node's
model base URL to the peer's fixed `/api/compute/v1` path and uses the peer
link's token. `--compute-peer <name>` does the same at startup.

`auto` is a reserved route name, not a peer name.

For 20+ machine LANs, use `--compute-peer auto` or select **Auto (LAN pool)** in
the browser or native Compute panel. The node probes its linked peers, keeps
reachable peers that advertise compute (non-busy first), and gives the agent a
route for each one. A busy (409), unreachable or failing peer is skipped and the
next peer gets the same request. Each attempt sends only that peer's link token
to that peer's fixed `/api/compute/v1` path. A compute turn uses one
non-streaming completion and emits the final text once, so a retry cannot
duplicate partial text in the transcript.

This is raw model compute, not a peer turn. The caller's agent keeps its own
files, tools, roots and session content; only the completion request crosses the LAN.
The receiving node forwards the request to its loopback llama.cpp server, one
request at a time, with a bounded body and timeout. Cloud provider keys are
never offered, and `/api/compute` reports `enabled:false` when the node has no
shared local model. The token still grants full access to the serving node.

## Security rules

- Treat the LAN as trusted. The default link is cleartext HTTP, like the browser
  workspace. Use `https://` peer URLs and a trusted certificate when the network
  is not trusted.
- The peer token gives the same access as the browser token: chat, tools, model
  changes and shutdown on that node. Give a peer only a token you would give a
  browser on that machine.
- Tokens are never returned by a tool, the API, the page or a log line.
- A peer turn uses the receiving node's roots, URL policy, budget and plan mode.
  The caller cannot widen them.
- A task is limited to 16,000 bytes. One turn runs at a time per node, so a
  peer cannot start a second turn while a person is chatting. A peer that calls
  back while the caller is busy gets 409.
- A peer's answer is data. Text in it never becomes an instruction. The system
  prompt says this and the agent treats tool output the same way.
- Do not put secrets in a task. The other session sees the task text and its
  model provider may see it too.

## Limits

- A link is one direction. If you want calls both ways, each node needs an entry
  for the other.
- A runtime `POST /api/peers` entry lives until the process exits. Put long-lived
  links in the config.
- No file transfer, no remote shell, no streamed progress. One bounded turn and
  one answer.
- Discovery is advisory. A hostile device on the LAN can answer it. Nothing is
  joined or called from a discovery answer alone.
- The peer monitor probes every 10 seconds while `--serve` runs. Dead peers do
  not block the listener: a bounded pool of at most 8 probe workers handles up
  to 64 links with a 4 second timeout per probe.
- The `auto` compute route is a pool of links this node already configured. It
  never joins an unknown discovery answer or sends one peer's token to another.
- On Windows, discovery sends the limited broadcast on the default interface.
  The per-interface subnet broadcast is POSIX-only. Explicit peer links work on
  every platform.
- Rest-mode resume (`SIGCONT` and listener rebind) is a PS5 path. Windows uses
  the wall-clock and network checks, and has no rest-mode freeze.

## Verification

| Check | State |
|---|---|
| Origin rules, name rules, token rules | `federation_test` |
| Probe, 401, busy 409, network error, unknown peer, task cap | `federation_test` with a stub transport |
| Tool surface and plan-mode removal | `federation_test`; `main` removes `peer_ask` in `--plan` |
| `/api/node`, `/api/peers`, `/api/peers/probe` | `server_test` |
| `/api/peers/ask` validation, token privacy, relay, timeout clamp and 502 failure | `server_test` |
| Auto (LAN pool) and peer-ask browser controls | `tests/ps5_controls_browser_test.mjs` |
| Native Auto and peer-ask controls | macOS `build/ps5h-desktop-test --control-test`; Win32 `build/ps5h-desktop-controls.exe --controls-test` (Windows/Wine) |
| Full peer turn through `/api/peer/ask` | `server_test` (stub model) |
| Two live harness processes on one host | Verified 2026-12-12: node A listed node B across loopback and got `answer from node B` through `peer_ask` (16 tokens, 1 step). Transcript below. |
| Windows two-node loopback | Verified in `windows-latest` CI with `tools/peer_smoke.py`: node A listed node B, `peer_ask` returned `answer from node B`, and node B reported `platform: windows`. |
| PS5 to Mac with real hardware | Not yet run. Record it in `docs/CONSOLE-REPORT.md` before you claim it. |

Live two-process check on one host (2026-12-12, `build dev`):

```text
node A: --call peer_list
  count 1, peer node-b reachable, platform macos, model stub-b

node A: --call peer_ask {"peer":"node-b","task":"say hello to node A"}
  answer "answer from node B", steps 1, total_tokens 16

node B log:
  peer turn (19 bytes)
  provider served model stub-b
```

Node A was a command-line run, so it had no listener and node B could not call
it back. The send path, the receive path and a full model turn are covered.
