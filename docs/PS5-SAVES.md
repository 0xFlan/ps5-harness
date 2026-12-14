# PS5 saves with Garlic SaveMgr

The PS5 build adds `save_*` tools. They call a Garlic SaveMgr instance on the
same console at `http://127.0.0.1:8082`. The save image never leaves the
console.

The tools are registered only in the PS5 build. Desktop builds do not see them.
Garlic SaveMgr does the privileged work: it mounts a save decrypted, exposes the
files, and re-encrypts the save when it unmounts. The harness never handles the
console's save keys.

## Requirements

- A PS5 with the harness package installed.
- Garlic SaveMgr v2.0.2 or later running on the same console. Start
  `garlic-savemgr.elf` before using the tools. SaveMgr listens on port 8082.
- An untouched backup of the save. Export one with Garlic's own page before any
  patch. The harness has no undo.

## Workflow

1. `save_status` checks that SaveMgr is reachable and shows whether a save is
   already mounted.
2. `save_list` returns the saves on the console. Each entry has an `idx`.
3. `save_mount` with `{"idx": N}` copies and decrypts that save.
4. `save_files` lists the decrypted files, their sizes and directory flags.
5. `save_read` with `{"name": "..."}` returns the size, a hex dump and text when
   the bytes look like text. The default preview is 16 KiB; `max_bytes` defaults
   to 4 MiB and can go to 8 MiB.
6. `save_patch` with `{"name": "...", "offset": N, "hex": "...", "confirm": true}`
   writes bytes into the mounted file. `hex` accepts spaces and a `0x` prefix.
   A patch is limited to 1 MiB.
7. `save_unmount` re-encrypts and seals the save. The console copy does not
   change until this step.

Example: write a 4-byte value at offset 0x120.

```json
{"name":"sdimg_0/data.bin","offset":288,"hex":"40420f00","confirm":true}
```

Call `save_unmount` afterwards. Start the game again so it reads the new save.

## Plan mode

`save_mount`, `save_patch` and `save_unmount` are in the shared mutating list.
Plan mode removes them together with the other write tools. `save_status`,
`save_list`, `save_files` and `save_read` stay available, so the model can
inspect saves without changing console state.

## Safety

- A game can store values with a checksum, compression or a different byte
  order. Correct bytes can still be rejected. Change one small value at a time.
- Do not expose port 8082 to the internet. SaveMgr has no authentication and
  anyone on the LAN can call it.
- The harness edits save files only. It does not read or change a running
  game's memory.
- If the mount fails, list the saves again. Indices come from a live scan and
  can change.

## Exploring the console

The existing tools already cover the console: `env_info`, `fs_tree`,
`file_info`, `fs_strings`, `hexdump`, `sysctl`, `resource_report` and the
`screen_*` tools. Use `save_*` only for the save container.
