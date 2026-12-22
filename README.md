# Carpal

*The bones between your Palm and your wrist.*

Carpal runs real Palm OS (68k) apps on the Pebble Round 2 and Pebble Time 2, in the spirit of the Fossil Wrist PDA: a
160x160, 16-grey Palm screen, touch as the stylus, and the watch buttons as hardware keys.

The proof of concept is Pieter Spronck's **Space Trader 1.2.2**, the original, unmodified Palm binary.

| Hold and slide to aim | Select for 2x zoom |
|---|---|
| ![Sliding between buttons with the magnifier, on a real watch](docs/magnifier.gif) | ![Zooming in and dragging around, on a real watch](docs/zoom.gif) |

| | | |
|---|---|---|
| ![Short range chart](docs/chart.png) | ![2x zoom](docs/zoom.png) | ![Encounter](docs/encounter.png) |

On the Pebble Time 2 (emulator), the Palm screen fills the full width:

| Short range chart | Menu |
|---|---|
| ![Short range chart on the Pebble Time 2](docs/time2-chart.png) | ![Menu on the Pebble Time 2](docs/time2-menu.png) |

It is not a full Fossil. An app on either watch gets 128 KB of RAM where the Fossil had 8 MB, so there is no
Palm ROM here. A 68000 interpreter runs the app's own code, and the Palm OS calls are
reimplemented in C. The font, interface drawing and the bundled Tally app are original.
Not affiliated with Palm, ACCESS, PalmSource, Fossil or Core Devices.

## Install

Download `carpal-spacetrader.pbw` from the releases page, turn on the developer connection in the
Pebble phone app, then:

    pebble install --phone PHONE_IP carpal-spacetrader.pbw

At about 390 KB per watch model it can be sideloaded but is over the 256 KB app-store resource limit.

## Build

    pebble build && pebble install --emulator gabbro    # Round 2; use emery for Time 2

## Use

| Input | Does |
|---|---|
| Touch | Stylus. Buttons snap to the nearest one; hold and slide to aim, lift to press |
| Up / Down | Page up / page down |
| Select | Switches between the whole screen (1.15x on Round 2, 1.25x on Time 2) and a 2x zoom: drag to pan, tap to press |
| `menu` below the screen | Opens the app's menu |
| `abc` (when a text field is active) | Opens the keyboard |
| Back | Quits the app; press again to force it |

The bundled app is `resources/app.prc`. For the small original sample instead:
`cp apps/tally.prc resources/app.prc`.

To run another app, replace `resources/app.prc` and rebuild. Use apps you have the right to use.

## Limits

- One app per build; there is no launcher.
- 48 KB of guest RAM, shared by the app's globals, heap and 4 KB stack. App code stays in flash.
- Databases: at most 4, with 8 records each, written to watch storage when closed.
- Only the floating-point operations Space Trader uses. No sound, Graffiti, IR, HotSync or alarms.
- Early days: Space Trader has not been played to the end, and memory is tight.
- An unsupported call stops the app and shows its number on screen.

## Layout

- `src/c/m68k.c` CPU, `mem.c` guest memory, heap and flash paging, `gfx.c` drawing
- `src/c/os.c` system calls, `os_win.c` windows and fonts, `os_ui.c` forms and controls,
  `os_dm.c` saved data
- `src/c/main.c` Pebble front end
- `tools/` font, Tally and `.prc` inspection scripts
- `tests/` CPU fuzzer (against Unicorn), heap test, PC runner, emulator taps

## Licence

Carpal is free software under the GNU GPL, version 2 or (at your option) any later version; see
`LICENSE`. Space Trader is copyright Pieter Spronck, under the same terms; its binary, licence and
complete source are in `apps/spacetrader/`.
