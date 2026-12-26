# Sources

Source nodes sit at the head of a flow: they EMIT `PnMessage`s onto an output
port and (almost always) have no input. Each message carries the envelope
(`topic`/`id`/`created`) plus a schemaless `data.*` bag; the three mandatory
bag members are `data.value` (canonical numeric reading, booleans encoded as
`0.0`/`1.0`), `data.output` (human-readable summary string) and
`data.success` (boolean). Sources split into three flavours by *what makes
them fire*: **periodic** ones subclass `PnAutoTrigger` (a background worker
thread ticks every `period` seconds — Clock, AutoInjector, AutoRandom,
Astronomical, Daily Timer); **manual** ones fire on a user gesture (Injector
click, Knob wheel, Switch click, Keypad key press, FileDrop drop, Panel Input
applet click); and **Pipe Reader** stands outside both — a plain `PnNode`
driven by an fd watch, firing whenever the far end of the pipe writes
(`pn-pipe-reader.c:51`). The manual
latch/value sources (Knob, Switch, Panel Input) additionally **announce once**
shortly after load via a one-shot `g_idle` scheduled in `constructed()`, so
downstream nodes learn their state without a first gesture.

`PnAutoTrigger` (`lib/pn-auto-trigger.c`) gives its subclasses two extra
properties for free: `period` (uint seconds, range 1–3600, default 1) and
`autostart` (boolean, CONSTRUCT_ONLY, default TRUE — tests pass FALSE for a
quiescent instance). The subclass overrides the `trigger` vfunc, builds the
message on the worker thread, and hands it to
`pn_auto_trigger_emit_on_main()` so signal listeners (which may touch GTK) run
on the main thread. `pn_auto_trigger_kick()` forces an immediate one-shot tick
(Astronomical uses it on property change).

## Clock

**Purpose** — Real-time-clock heartbeat. Emits one message per `period`
seconds carrying the current local time, decomposed into the data bag
(`lib/pn-rtc.c:39`).

**When to use** — As a tick generator / heartbeat to drive downstream work on
a schedule, or to stamp the current time into a flow. Differs from
AutoInjector (which emits a *fixed configured* payload) by emitting the *live*
clock decomposition each tick.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-rtc.c:100`).

**Settings** — Only the inherited `period` (uint seconds, 1–3600, default 1).
No own properties; the settings dialog is built generically from the
`PnAutoTrigger` `period` pspec.

**Emits** — On every worker tick (`pn-rtc.c:40`). Topic: default (NULL).
Writes: `value` (Unix epoch as double, canonical), `epoch` (int64, full-width
instant), `year`, `month`, `dom`, `hour`, `minute`, `second` (ints),
`timezone` (DST-aware local abbreviation, e.g. "CET"/"CEST"), `success`
(always TRUE), `output` (spoken sentence "The time is HH:MM:SS.").

**Gotchas** — `value` is the epoch seconds (not a 0/1 flag); `epoch` keeps the
same instant at full int64 width. The amber colour + `fa-clock-o` icon are set
in both `class_init` and `init`.

## Injector

**Purpose** — Manual one-shot source. Emits a single configured message when
the user clicks its fire button on the worksheet (`pn_inject_fire`,
`lib/pn-inject.c`), and, with `at-start` on, once when the worksheet starts.

**When to use** — To kick a flow by hand — testing, triggering an action,
injecting a fixed payload on demand — or, with `at-start`, as a one-shot
constant source. The auto-firing cousin is AutoInjector
(no button, ticks on a timer); use Injector when you want a manual one-shot.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-inject.c:188`).

**Settings** (`g_object_class_install_properties`, `pn-inject.c:191`):
- `text` (string, default "Injector activated.") — payload emitted as
  `data.output`. Empty/NULL is fine for a number-only message: `data.output`
  is then `""`.
- `value` (double, default 0.0) — number emitted as `data.value`.
- `success` (boolean, default TRUE) — emitted as `data.success`.
- `at-start` (boolean, default FALSE) — fire once when the worksheet starts.
- `button-icon` (string, default NULL/empty) — freedesktop icon name shown on
  the worksheet fire button; empty keeps the legacy compact play-triangle tab,
  a name swaps in a wider themed-icon button. Picked via the Settings dialog's
  icon combo in the `pn-inject-gui.c` companion.

**Emits** — On `pn_inject_fire()` (user click, or the start with `at-start`). Topic: default. Writes
`output` (text), `value`, `success`.

**Gotchas** — `at-start` is read by a one-shot idle scheduled in
`constructed()`, so turning it on later sends nothing until the next load.
Paste fires it again, and so does an undo/redo that rebuilds the node: one
that brings it back or changes its JSON other than the position.

## FileDrop

**Purpose** — Desktop drop target. Paints a drop-area rectangle below its
header; dropping a file emits one message describing it. Image drops decode
to a `GdkPixbuf`, resize the area to the image's aspect ratio, show a preview,
and emit a `PnImageMessage` that carries the decoded image by pointer
(`pn_filedrop_drop_file`, `lib/pn-filedrop.c:206`).

**When to use** — To pull a file (especially an image) into a flow by
drag-and-drop from the desktop/file manager, e.g. feeding an image-processing
graph. The actual GTK drag-and-drop is in `pn-worksheet.c`, which calls the
public `pn_filedrop_drop_file()`.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-filedrop.c:397`).

**Settings** (`pn-filedrop.c:400`) — appearance only, both `PnColor` boxed
properties that just affect painting:
- `area-color` (default white) — fill of the drop-area rectangle.
- `border-color` (default dark grey ~70/255) — the 1 px frame.

**Emits** — On a drop (no timer, no startup-announce). Topic: default.
- *Image drop* → `PnImageMessage` with pixels riding the pixbuf pointer (never
  in the JSON bag). Writes `filename`, `path`, `mimetype`, `image`=TRUE,
  `width`, `height` (ints), `size` (int64, omitted if unreadable), `success`
  =TRUE, `output` = "basename (w×h)".
- *Non-image drop* → plain `PnMessage`: `filename`, `path`, `mimetype`
  (octet-stream fallback), `image`=FALSE, `size` (if readable), `success`
  =TRUE, `output` = basename.

**Gotchas** — "Is it an image?" is decided by *trying* to decode with
gdk-pixbuf (a NULL return falls through to the plain-file path). Node geometry
is dynamic: `get_size`/`get_header_height` derive the drop-area height from the
image aspect ratio, clamped 80–360 px (`pn-filedrop.c:117`). gdk-pixbuf is an
allowed core dep, so this logic tier stays GTK-free; the cairo painter lives in
the `pn-filedrop-gui.c` companion, which reads state through the GTK-free
`pn_filedrop_get_paint_state()` seam (`pn-filedrop.c:166`).

## Switch

**Purpose** — Two-position latching slide switch. Clicking the slider toggles
the latch and emits `data.value` 1.0 (on) / 0.0 (off);
`pn_switch_toggle()` flips and emits in one step
(`lib/pn-switch.c:519`). Unusually for a source it also has an *input* and
acts as a value-latch on inbound traffic.

**When to use** — A manual on/off latch the user reads off the slider, or a
loop-breaking latch in a relay-status feedback chain. Use over Knob when the
value is binary; over Injector when you want a persisted latched state plus
inbound drive.

**Ports** — `has_input = TRUE`, `has_output = TRUE` (`pn-switch.c:435`) — the
only Source here with an input.

**Settings** (`pn-switch.c:438`):
- `on` (boolean, default FALSE) — latched position. Writing it programmatically
  flips the visual state *without* emitting; use `pn_switch_toggle()` to flip
  and emit.

**Emits** — Three triggers. Two of them mint a message through the overridable
`build_outbound_message` vfunc (`pn-switch.c:117`): the user click /
`pn_switch_toggle()`, and the startup-announce one-shot. The third — an
inbound message whose `value` crosses the 0.5 midpoint — is **forwarded
verbatim** via `pn_node_emit_message (node, message)` (`pn-switch.c:235`) and
does *not* go through the vfunc, so a subclass that overrides the outbound
message shapes the gestures but not the passthrough. Default outbound writes
`value` (1.0/0.0) and `success` (mirrors `on`). Topic: default.

**Gotchas** — `receive()` (`pn-switch.c:182`) is a *latch with edge-trigger*:
an inbound `value` equal to the current latch is **dropped on the floor** (no
forward) to break relay-status feedback loops; an inbound message with no
usable numeric `value` passes through untouched with the latch unchanged.
Midpoint test is `value > 0.5`. Startup-announce fires once via a
`constructed()` `g_idle` (`pn-switch.c:371`), gated at *fire* time by
`announce_on_startup` (default TRUE) — read late because subclass props (e.g.
`PnTasmotaSwitch`'s enforce-on-startup) are applied by the loader after
`constructed()`; outward-effect subclasses clear the flag so opening a
worksheet never actuates hardware. Cairo slider painter lives in
`pn-switch-gui.c`; `pn_switch_hit_slider()` (`pn-switch.c:251`) lets the
worksheet route a slider click.

## Knob

**Purpose** — Rotary knob source. A dial on the node header; spinning the mouse
wheel over it turns the knob and emits `data.value` mapped onto `[min, max]`
(`pn_knob_scroll`). Dragging the dial up/down turns it too (`pn_knob_drag`,
150 px = whole range, one message per change); the node shows the value and unit
while it is turned (`pn_knob_is_turning`). The dial can be placed on the desktop
layout (not on the panel band) and turned in `pipnode-desktop` the same way.

**When to use** — Hand-dial a continuous value into a flow (a setpoint, a test
input). Use over Switch when the value is continuous rather than binary.

**Ports** — `has_input = TRUE`, `has_output = TRUE`.

**Reads** — `data.value` (number or numeric string): turns the knob there,
clamped but not snapped to `step`, and emits the knob's own message. Dropped
when the knob already stands there (so a knob ↔ device ring settles) or when
there is no number (`pn_knob_receive`). While the user turns the knob, and for
1 s after, numbers wait and only the last is taken: late reports from a device
in the ring would otherwise go round forever.

**Settings** (`pn-knob.c:418`):
- `min` (double, default 0.0) — value at fully-left.
- `max` (double, default 1.0) — value at fully-right.
- `value` (double, default 0.0) — current position, kept clamped into
  `[min, max]` (tolerates an inverted range). Writing `value` (or `min`/`max`)
  turns the dial *without* emitting.
- `step` (double ≥ 0, default 0) — what a wheel notch moves the value by; every
  notch lands on `min + k*step` or an end of the range. 0 = 1/24 of the range.
  Wheel and drag only: `value` and D-Bus `SetControlValue` are not snapped.
- `unit` (string, default empty) — shown after the value while turning and in the dial's tooltip
  (`pn_knob_dup_value_text()`); not in the message.

**Emits** — On a wheel notch or a drag that changes the value, when an input message moves it, on D-Bus `SetControlValue`, and once at startup. Topic:
default. Writes just `value` (the canonical reading). Note it does **not** set
`output` or `success`. With `step` 0 one full sweep = 24 wheel detents
(`PN_KNOB_SCROLL_TICKS`), so a notch moves by `(max-min)/24`.

**Gotchas** — Writing the properties never emits. A position set by a message
is saved in the document, as with Switch. Startup-announce: one-shot `g_idle` in `constructed()`
(`pn-knob.c:361`) emits the loaded position once after the graph is wired;
`dispose()` pulls the idle if the node dies first. Cairo dial painter in
`pn-knob-gui.c`, reading position via `pn_knob_get_value_fraction()`
(`pn-knob.c:161`); `pn_knob_hit_knob()` is the worksheet hit-test.

## Keypad

**Purpose** — A key pad in the node's client area. Clicking a key emits one
message naming the key (`pn_keypad_press`, `lib/pn-keypad.c`). Does **no**
arithmetic and holds no accumulator — it is an input device; the natural
partner downstream is the Calculator Engine (`PnCalcEngine`).

**When to use** — Hand-type digits/operators into a flow (a setpoint entered
digit by digit, a test expression, a PIN pad). Use over Knob when the input is
discrete keystrokes rather than a continuous dial.

**Ports** — `has_input = FALSE`, `has_output = TRUE`.

**Layouts** — the `layout` enum picks the key table (`PnKeypadLayout`,
`lib/pn-keypad.h`):
- **Basic Calculator** (default, `PN_KEYPAD_LAYOUT_CALCULATOR`) — 4×5 grid:
  ten digits, `.`, the four operators, `=`, `C`, `CE`. `0` spans two columns,
  `=` two rows.
- **Decimal Keyboard** (`PN_KEYPAD_LAYOUT_DECIMAL`) — 3×4 grid, telephone
  order (`1 2 3` on the TOP row, `* 0 #` on the bottom): the ten digits plus
  `*` and `#`, kind `symbol`. No point, no operators, no clear keys. Every
  key a single cell.
- **Hex Keyboard** (`PN_KEYPAD_LAYOUT_HEX`) — 4×4 grid, `0`..`F` counting
  left to right. `A`..`F` are kind `digit` with `value` 10..15 (fold with
  `acc * 16 + value`); they differ only in the paint. `C` here is twelve, NOT
  the calculator's clear key.
- **Phone Keyboard** (`PN_KEYPAD_LAYOUT_PHONE`) — the decimal grid, key for
  key, with the letter groups under the digits (`2` = ABC … `9` = WXYZ).
  Those keys add `letters` to the message; `1`, `0`, `*`, `#` have none.

The enum **nicks are the saved-file values** ("Basic Calculator" /
"Decimal Keyboard" / "Hex Keyboard" / "Phone Keyboard") and the combo-box
labels in the settings dialog. The node's **width follows the column count**
(200 px calculator/hex, 152 px decimal, 188 px phone — wider keys so "PQRS"
fits; height always the same), so the key size stays about equal on all four.

**Settings** — `layout` (above) plus appearance: `background-color` (the
case), `key-color` (plain key faces), `accent-color` (the picked-out keys:
operators + `=`, `*` + `#`, `A`..`F` — driven by the key table's `accent`
flag, NOT by `kind`, which is why the hex letters can be highlighted while
still calling themselves digits), `text-color` (legends; a `sublabel` is
painted 40% of the way toward the key face).

**Emits** — one message per key press. Topic: default. Writes:
- `key` (string) — the machine-readable code: `0`..`9` plus the layout's own
  (`.`, `+`, `-`, `*`, `/`, `=`, `C`, `CE`, or `*` and `#`). Operator keys
  *paint* `×` `÷` `−` but always emit the ASCII form, so `data.key`
  concatenates straight into an expression string.
- `kind` (string) — `digit`, `point`, `operator`, `equals`, `clear`,
  `clear-entry`, `symbol`. Lets a Filter/Value Router split the stream without
  matching ten digit codes. Note `*` is `operator` on the calculator pad but
  `symbol` on the decimal one — same code, different meaning.
- `value` (double) — **digit keys only**, 0..9 (0..15 on the hex pad, via
  `g_ascii_xdigit_value`). Deliberately absent on every other key, so a
  downstream numeric node eats the digits and ignores the rest.
- `letters` (string) — **the phone pad's lettered keys only**, e.g. `PQRS`.
  Absent (not empty) everywhere else.

**Gotchas** — No startup announce (nothing to report, unlike Knob/Switch): the
node is silent until a key is pressed. The class pins
`paint_plot_skip_zoom = TRUE`, so a body press lands on a key instead of
lifting the node into the centred zoom overlay; the header still selects,
drags and double-click-opens the settings dialog. A click in the gap between
two keys presses nothing. Key **indices are per layout**: `pn_keypad_press()`
takes an index into the node's *current* table, and switching layout drops the
pressed highlight for that reason. `pn_keypad_press_code()` returns FALSE for
a code the current pad lacks (`.` on the decimal one). The layout tables are
published in `pn-keypad.h` and both the painter (`pn-keypad-gui.c`) and the
worksheet hit-test (`pn_keypad_hit_key`) place keys through the one shared
`pn_keypad_key_rect_in()`, so seen pixel and pressed key cannot drift apart.
Worksheet routing lives alongside the Switch/Inject button handling in
`pn-worksheet.c` (`hit_test_keypad_key`).

## Panel Input

**Purpose** — Source driven by an XFCE panel applet over D-Bus. The background
engine calls `pn_panel_input_send()` with a numeric value, or
`pn_panel_input_send_event()` to report an applet mouse event
(`lib/pn-panel-input.c:233`). The I/O counterpart of Panel Display.

**When to use** — Wire a physical XFCE panel button click into a worksheet (route
on topic, speak the output, toggle a Switch, count clicks…). Use when the
trigger comes from the panel applet rather than the worksheet canvas.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-panel-input.c:193`).

**Settings** (`pn-panel-input.c:196`):
- `value` (double, default 0.0) — numeric value carried on the next emitted
  message; restored from the worksheet on load, announced once on startup, and
  updated each `pn_panel_input_send()`.

**Emits** — Three paths:
1. *Value send* (`pn_panel_input_send`, `pn-panel-input.c:233`) — topic
   default; writes `value`, `success`=TRUE.
2. *Mouse event* (`pn_panel_input_send_event`, `pn-panel-input.c:265`) — topic
   `"<event>/<button>"` e.g. `click/left`; writes `output` ("Applet <button>
   mouse button <verb>."), `value` = button number (1 left / 2 middle / 3
   right, else `buttonN`), `button` (name), `event` (e.g. "click"), `success`
   =TRUE.
3. *Startup-announce* — emits the loaded `value` once.

**Gotchas** — A mouse event does **not** disturb the configured `value`
property (it ships the button number on that message's `value` only).
Startup-announce one-shot via `constructed()` `g_idle` (`pn-panel-input.c:150`),
same deferred-wiring rationale as Switch/Knob. Renders with the default node
painter — no gui companion. `fa-hand-pointer-o` icon (FontAwesome 4.7).

## AutoInjector

**Purpose** — Auto-firing cousin of Injector: emits the same configured payload
every `period` seconds with no external prodding
(`pn_auto_injector_trigger`, `lib/pn-auto-injector.c:61`).

**When to use** — A steady heartbeat for downstream nodes — a constant Graph
baseline, an "alive" pulse for a Watchdog, or a stub source while a real probe
is built. No fire button; use Injector for a manual one-shot instead.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-auto-injector.c:211`).

**Settings** (`pn-auto-injector.c:214`) — plus inherited `period`:
- `output` (string, default "AutoInjector activated.") → `data.output`.
- `value` (double, default 0.0) → `data.value`.
- `success` (boolean, default TRUE) → `data.success`.

**Emits** — Every worker tick. Topic: default. Writes `value`, `success`, and
`output` (when non-NULL) — exactly the three canonical members, so it slots
into the same wiring an upstream probe would.

**Gotchas** — Payload fields are read under an instance `mutex` so a
mid-tick property change can't half-apply into an in-flight message (worker
thread vs main-thread setters). Orange body (vs Injector's teal) signals
"this one fires itself"; shares the `fa-paper-plane` glyph.

## AutoRandom

**Purpose** — Auto-triggered sibling of AutoInjector that fills `data.value`
with a freshly *sampled* random number every `period` seconds, over a
configurable range and distribution (`pn_auto_random_trigger`,
`lib/pn-auto-random.c:228`).

**When to use** — Synthetic noisy signal for a Graph, a known-distribution
stress test for a Filter, or a stand-in for a probe whose dynamic range is
already known. Use over AutoInjector when you want a varying rather than fixed
value.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-auto-random.c:415`).

**Settings** (`pn-auto-random.c:418`) — plus inherited `period`:
- `output` (string, default "AutoRandom sample.") → `data.output`.
- `min` (double, default 0.0) — lower bound, inclusive.
- `max` (double, default 1.0) — upper bound, inclusive. `min > max` is swapped
  silently.
- `distribution` (enum `PnAutoRandomDistribution`, default `uniform`;
  registered GType so the dialog renders a combobox — nicks `uniform` /
  `normal` / `triangular` / `exponential`). normal = Gaussian, mean=midpoint,
  stddev=range/6; triangular = symmetric apex at midpoint; exponential =
  lambda 3/range, biased toward `min`. Every draw is clamped to `[min, max]`.
- `success` (boolean, default TRUE) → `data.success`.

**Emits** — Every worker tick. Topic: default. Writes `value` (sampled,
clamped), `success`, and `output` (when non-NULL).

**Gotchas** — Each instance owns a `GRand` seeded with time **plus its own
address bits** so two AutoRandoms dropped together don't lock-step
(`pn-auto-random.c:471`). RNG is touched only on the (serialised) worker
thread, so it lives outside the payload `mutex`; the other fields are
mutex-guarded as in AutoInjector. Coral/salmon body + `fa-random` glyph
distinguish it from the paper-plane injectors.

## Astronomical

**Purpose** — Emits the Sun's position and the day's solar events for a named
city, recomputed every `period` seconds (default 60). The city is geocoded to
lat/lon once via the shared `pn-geocode` lookup (Open-Meteo, the only network
call, cached); everything else is computed locally from the NOAA
solar-position equations in `pn_astronomical_compute()`
(`lib/pn-astronomical.c:54`).

**When to use** — A daylight signal: wire the boolean Sun up/down into an Edge
detector for sunrise/sunset, or into a Switch/Filter to gate a flow on
daylight. Also exposes altitude, azimuth, day length and event times for
richer scheduling.

**Ports** — `has_input = FALSE`, `has_output = TRUE` (`pn-astronomical.c:595`).

**Settings** (`pn-astronomical.c:598`) — plus inherited `period`:
- `city` (string, default "") — place to compute for; geocoded once through
  Open-Meteo (re-geocodes when changed). Empty city stays quiet (no emission).
- `datum` (enum `PnAstronomicalDatum`, default `PN_ASTRO_DATUM_SUN_IS_UP`;
  registered GType → combobox, nicks are the visible labels and the serialised
  strings). Selects which computed quantity drives `data.value`: "The Sun is
  up" (1.0 up / 0.0 down), "The Sun is down" (inverse), "Sun altitude
  (degrees)", "Sun azimuth (degrees)", "Day length (hours)".

**Emits** — Every worker tick (`pn_astronomical_trigger`,
`pn-astronomical.c:353`). Topic: default. Always writes the full field set
regardless of `datum`: `value` (the chosen datum), `success`, `sun_up`
(bool), `sun_altitude`, `sun_azimuth`, `day_length` (doubles), `solar_noon`
(ISO 8601 string in the location tz), `sunrise`/`sunset` (ISO 8601, omitted in
polar day/night), `latitude`, `longitude` (doubles), `city`, `country`
(strings), `timezone` (IANA name), `output` ("At <place> the Sun is
up/down"). On a geocode failure it emits `city`, `success`=FALSE and an
`output` reason instead.

**Gotchas** — Geocoding runs on the worker thread (`astro_ensure_coords`,
`pn-astronomical.c:263`), cached under `mutex` keyed on `geo_key` (the city it
was resolved from); a failed lookup nulls `geo_key` to force a retry next tick.
Changing `city` or `datum` calls `pn_auto_trigger_kick()` to re-emit promptly
(`pn-astronomical.c:554`). Times are formatted in the location's own IANA time
zone (falls back to UTC if the geocoder didn't supply one); sunrise/sunset/noon
are for the calendar day of the queried instant in that zone. `sun_up` uses the −0.833°
refraction-corrected horizon so it agrees with the reported times. `fa-sun-o`
icon.

## Daily Timer

**Purpose** — A weekly on/off schedule. The user builds a list of intervals —
each a day of the week (or "Every day"), an on time and an off time — and the
node emits `value` = 1.0 when local wall-clock time enters any interval and
0.0 when it leaves the last one (`lib/pn-daily-timer.c`).

**When to use** — Time-of-day automation: heating windows, lights on at dusk
hours, a relay that must be on 07:00–09:00 on weekdays. Wire straight into a
Tasmota Switch, an LED, or any `value > 0.5` consumer. Differs from Clock
(which emits the live time every tick) and from AutoInjector (a fixed payload
on a period): the Daily Timer emits *only at transitions*, and its payload is
the schedule's verdict.

**Ports** — `has_input = FALSE`, `has_output = TRUE`.

**Settings** — plus inherited `period`:
- `schedule` (string, default **one example interval**
  `[{"day":-1,"on_hour":7,"on_minute":0,"off_hour":9,"off_minute":0}]` —
  `PN_DAILY_TIMER_DEFAULT_SCHEDULE`, `pn-daily-timer.c:51`; dropping a Daily
  Timer and opening it shows what an interval looks like rather than a blank
  grid. Clearing every row leaves `"[]"`, which is always off) — canonical JSON array of
  `{day, on_hour, on_minute, off_hour, off_minute}` objects. `day` is 1
  (Monday) … 7 (Sunday) matching `g_date_time_get_day_of_week()`, or `-1` for
  every day. Normally edited through the dialog's row editor (day combo + four
  spin buttons + Add/Remove), a `build_class_tab` override installed by the
  gui tier (`pn-daily-timer-gui.c`) in the same shape as the Set and Filter
  rule editors.

**Emits** — Only on a state *change*, from the `PnAutoTrigger` worker tick.
Topic: default. Writes `value` (1.0 / 0.0), `success` (boolean, same state) and
`output` (`"on"` / `"off"`).

**Startup announce** — The first poll after construction always emits,
whichever state it finds; `last_state` is a tri-state (-1 until first poll).
`PnAutoTrigger` clamps that first tick to one second after construction, by
which time the loader has wired the graph and applied `schedule`, so the
announce reaches downstream. Setting `schedule` resets `last_state` to -1, so a
schedule edit re-announces rather than waiting for the next edge.

**Gotchas** — Interval bounds are half-open `[on, off)`, so back-to-back
intervals neither overlap nor leave a one-minute gap. An off time **at or
before** the on time wraps past midnight into the next day (Friday 22:00–06:00
is on through Saturday morning); the containment test therefore also checks the
*previous* day's wrapping rows, and the previous-day lookup wraps Sunday→Monday.
`on == off` is degenerate and the row is dropped at compile time. State is
recomputed from the clock every tick (never tracked incrementally), so
suspend/resume, NTP steps and DST changeovers self-heal. The compiled interval
cache and `last_state` are guarded by a `GMutex` because the trigger reads them
on the worker thread while the dialog writes `schedule` from the main thread.
`fa-calendar` icon (FontAwesome 4.7).

---

## Pipe Reader

**Purpose** — Read a named pipe (FIFO) and emit one message per
newline-terminated line another process writes into it
(`emit_line`, `lib/pn-pipe-reader.c:95`). The source half of the pipe pair; its
sink counterpart is **Pipe Writer**.

**When to use** — To feed a flow from a shell script, cron job or another
local program without a broker (`echo on > /tmp/x.fifo`), or — in *JSON
message* format — to receive whole messages from another pipnode process's
Pipe Writer. Use MQTT Source instead when the producer is on another host.

**Ports** — `has_input = FALSE`, `has_output = TRUE`
(`lib/pn-pipe-reader.c:447`).

**Settings**
- `pipe-path` (string, file editor, default `""`) — the FIFO; a leading `~`
  is expanded via `pn_path_expand()` (the typed form is saved). Created with
  `mkfifo` (0666 minus umask) when missing; an existing non-FIFO is refused
  and left untouched (`pn_pipe_claim`, `lib/pn-pipe-common.c`).
  Lifetime: a FIFO the node created (`pn_pipe_claim`, process-wide use
  count shared by Reader/Writer on one path) is unlinked when the last
  user changes path or is deleted (`PnNode::deleted`, emitted by PnFlow on
  a real delete, not on `pn_flow_clear`); kept on dispose (close/quit/
  reload). Pre-existing FIFOs are never removed. The dialog's file editor
  commits on Enter/focus-out, not per keystroke.
- `format` (enum `PnPipeFormat`, default **Output text**) — *Output text*: the
  line → `data.output`, `data.value` = the line's number when the whole
  (blank-trimmed) line is one else `0`, `success = true`, node topic.
  *JSON message*: the line is a `pn_message_deserialize` envelope (topic / id /
  created / data / blobs kept, source re-stamped to the reader; node topic when
  the envelope has none) or a bare data object; blank lines skipped.

**Emits** — One message per line, from a main-loop `g_unix_fd_add` watch
(`on_readable`, `lib/pn-pipe-reader.c:228`). Failures (cannot create/open,
invalid JSON line, line that is not UTF-8, read error) emit `success = false` with the reason in
`output`, and open failures also set `has_error`.

**Gotchas** — Never blocks: opened `O_RDONLY|O_NONBLOCK`, and the node holds
its own `O_WRONLY` end open (`keep_fd`) so writers disconnecting never produce
EOF/POLLHUP (which would spin the watch) — writers can come and go freely. The
open runs from an idle after construction / path change (properties load after
`constructed()`, wires later), so `pn_pipe_reader_is_open()` is FALSE until the
main loop turns. A trailing `\r` is stripped; an unterminated line longer
than 1 MiB (`PN_PIPE_MAX_BUFFER`) is flushed as is (never in the middle of a character). At most 16 × 64 KiB is read
per wakeup. Starts red (no path). `fa-sign-in` icon (FontAwesome 4.7).
