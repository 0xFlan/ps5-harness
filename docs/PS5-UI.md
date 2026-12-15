# PS5 workspace UI

These are real Chromium renders of the page the PS5 browser opens, at
1920x1080. Chromium reported a simulated DualSense controller so the input pill
and the controller hint are visible. No physical PS5 was used for the images.
The page itself is the same one the console serves.

![Console workspace](screenshots/ps5-home.png)

![Tools panel](screenshots/ps5-tools.png)

![Composer model picker](screenshots/ps5-model-menu.png)

![Composer effort picker](screenshots/ps5-effort-menu.png)

![White composer focus](screenshots/ps5-input-focus.png)

![Model panel](screenshots/ps5-model.png)

![Model fields and apply control](screenshots/ps5-model-actions.png)

![Input help](screenshots/ps5-input-help.png)

![Workspace-write sandbox with smart approvals](screenshots/ps5-access.png)

## Access control

The top bar shows the active sandbox and approval policy, for example
**Workspace write · Smart**. The same values come from `sandbox` and
`approvals` in the config, the `PS5H_SANDBOX` and `PS5H_APPROVALS` environment
variables, or the `--sandbox` and `--approvals` flags.

The status pill is also the access switch. Press Cross on it to open a dialog
with the three sandbox modes and the three approval policies. Cross applies a
choice at once. Full access first shows a warning; **No** returns to the list
and the mode does not change. Circle closes the dialog. The page calls
`/api/access`; the server refuses a change while a turn runs, so a turn keeps
the access it started with.

When a tool needs an approval, the page shows a modal with the tool, the
command or summary, an **Approve once** button and a **Deny** button. Escape
denies. If the modal is not answered before the timeout, the waiting tool gets
an error and does not run. The page polls `/api/state` for the pending request
and resolves it through `/api/approval`.

![Approval dialog](screenshots/ps5-approval.png)

A live stub turn displayed this modal. The approval test then denied the
request through `/api/approval`; the model received
`tool error: approval was denied by the user` and the file was absent. A second
run approved the request and the file was written.

## Controller map

The browser reads the controller connected to the device that runs the page.
The console driver uses the same button meanings for `screen_press`.

| Button | Action |
|---|---|
| D-pad or left stick | Move focus; left/right on a focused picker changes the choice in place |
| Cross | Activate the focused control; a checkbox toggles; a text field opens the keyboard |
| Circle | Close a picker, the keyboard or help; otherwise release focus |
| Square | Open the on-screen keyboard; backspace while it is open |
| Triangle | Focus the message composer |
| L1 / R1 | Move to the previous or next panel: Activity, Tools, Compute, Model, Home |
| L2 / R2 | Scroll the transcript |
| Options | Toggle the on-screen keyboard |
| Create | Open input help |
| Composer pickers | D-pad moves through model, effort or reasoning rows; Cross selects |
| Access pill | Cross opens sandbox and approval choices; Cross applies; Circle closes |
| Touchpad or R3 | Click the virtual pointer |
| L3 | Show or hide the virtual pointer |

## Layout decisions

- The bottom composer has **Model**, **Effort** and **Reasoning** pickers. The
  old question-mark button is gone. Help is still on the top input pill and on
  the Create button. The three pickers are the controller-first path: D-pad to
  one, Cross to open, D-pad to a row, Cross to apply, Circle to close. The full
  Model panel stays available through the rail and through L1/R1.
- **Effort** is a reply budget, not a hidden reasoning field. Auto uses the
  provider default. Light, Standard, Deep and Max set 1,024, 4,096, 8,192 and
  16,384 reply tokens. A model that advertises a larger output ceiling adds a
  **Model max** row, and a stored value between rows keeps its own row. The
  menu says **Reply budget** so the label matches the real request.
  **Reasoning** is separate and sends the provider's `reasoning_effort` hint
  (`none`, `minimal`, `low`, `medium`, `high`, `xhigh`, `max` or the provider
  default) unchanged.
- The model picker lists the current model and the cloud presets. A choice on
  the same endpoint sends only the model ID. A choice on another endpoint also
  sends its base URL and key-source name. On-console GGUF choices stay in the
  full Model panel because they need a path and a port.
- A picker opens above the composer, puts focus on the active row, and closes on
  Escape, Circle or an outside click. The model picker has **All model
  settings**, which opens the full Model panel. L1/R1 cycle every inspector
  panel, so the full form is one button away from any panel.
- The composer focus border is white. The old green focus and selected state are
  removed. Keyboard and microphone glyphs use flex centering in equal circular
  buttons.
- Panel titles use the larger PS5 settings size. Model fields use hairlines and
  a white primary Apply button. Session counters have their own section label.
- The inspector tabs stay on one line at 1080p. A wrapped Home tab made the
  controller path longer.
- A connected controller shows its name in the top bar and a short button hint
  in the composer. The hint is hidden on narrow screens.
- Focusable controls get a visible 2 px ring when a controller is connected.
  Navigation buttons are at least 44 px tall in controller mode.
- The page embeds Hind Light, Regular and Medium (SIL Open Font License 1.1)
  as WOFF2 data URIs under the family `PS5 UI`. Every face tries the console's
  Sony SST first. SST is proprietary and is not distributed. The page makes no
  font request.
- The content security policy allows `data:` for fonts only
  (`font-src 'self' data:`). Scripts and connections stay on `'self'`.

## What is checked

- One 1920x1080 Chromium pass with a simulated DualSense: D-pad moved focus,
  R1 opened Tools, Triangle focused the composer, Square opened the keyboard,
  Circle closed it, and L1 returned to Activity.
- A second 1920x1080 Chromium pass checked the new controls: the model picker
  listed 14 choices, opened the active row, showed its footer, and returned
  focus to its trigger after Escape. The effort picker listed five budgets.
  Choosing Deep wrote `max_tokens: 8192`; choosing Standard wrote `4096`.
- The composer focus border computed as `rgb(255, 255, 255)`, not green.
- Passes at 1280x720 and 390x844 CSS showed no horizontal overflow. The 1280
  pass kept all inspector tabs on one row.
- The same passes found no failed resource requests.
- `ps5_controls_browser_test` runs in `make test` with headless Chrome and an
  injected Standard Gamepad. R1/L1 cycled the inspector panels. D-pad moved
  focus to Reasoning effort, three right presses set High, D-pad moved to
  Apply, and Cross applied it. `/api/state` reported
  `reasoning_effort=high`; the following turn's cloud provider request carried
  `reasoning_effort: "high"`. The composer Reasoning menu then changed the
  field to Low with Cross and the D-pad, and back to High, without opening the
  Model panel. Cross toggled the on-device model, Apply switched it, and the
  local provider request had no `reasoning_effort`. The access pill then
  switched the sandbox to Read-only and approvals to Always ask through the
  dialog, checked both in `/api/state`, and restored Workspace write and Never
  ask. Cross on Full access showed the warning and put focus on **Allow full
  access**; **No** left the mode unchanged. Cross on Full access again, then
  Cross on **Allow full access**, set the mode to full-access in
  `/api/state`; the test then restored Workspace write. Circle closed the
  dialog and returned focus to the pill.
- `console_ui_test` drives the console surface through `screen_press`: Cross
  cycles Reasoning effort to High and Apply sends `reasoning_effort: high` to
  the host.
- `make test` and the PS5 cross build are the regression checks for the page
  source and the package.
- The access-control pass loaded the page with `workspace-write` and `manual`,
  checked the status pill, and opened a live pending `fs_write` approval. A
  deny left the file absent; an approve wrote it. The buttons were resolved
  through the same API path, not clicked by a person.

The save tools are registered only in the PS5 build, so they appear in the
Tools panel on the console and not in a host screenshot. See
[`PS5-SAVES.md`](PS5-SAVES.md).
