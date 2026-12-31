# Files

**Files** — a premium file explorer for S2
homebrew by **FerreiraPablo** (native `libounce` build; internal
project name *File Explorer Premium*), designed from a synthesis of
Material 3, Fluent 2, Carbon, Atlassian and Ant Design guidelines.
The full rulebook lives in [`docs/DESIGN_SYSTEM.md`](docs/DESIGN_SYSTEM.md)
with machine-readable [`docs/tokens.json`](docs/tokens.json).

## Screenshots

Console captures (light and dark themes, rubber-band multi-select,
media player, homebrew launcher):

| Light | Dark |
| --- | --- |
| ![Grid view, light theme](docs/shots/grid-light.png) | ![Grid view, dark theme](docs/shots/grid-dark.png) |

![Rubber-band multi-select](docs/shots/rubber-band-select.png)

![Media player](docs/shots/media-player.png)

![Homebrew launcher with embedded .nro icons](docs/shots/homebrew-launcher.png)

## Features

- Sidebar: Favorites, Recents (top 5), Locations, Network (FTP
  connections with titles), Trash (drag-to-delete, restore, empty).
- Per-pane path bar (breadcrumb + tap-to-edit path), Grid/List views,
  sort (Name/Date/Size/Kind), search, hidden-file toggle.
- Split view: 1–3 independent panes, resizable dividers, sidebar
  slides away; panes spring-animate on layout changes.
- Selection: tap, long-press multi-select, rubber-band (mouse:
  immediate; touch: after long-press — plain touch-drag scrolls,
  and only the thumbnail zone counts as an item hit), Shift-range,
  Ctrl-toggle, keyboard shortcuts, empty-area tap clears selection.
  Overscroll rubber-bands and springs back to the limit.
- Drag & drop everywhere (files/folders between panes, into folders,
  sidebar targets, trash) with group drags, spring-loaded folders,
  and full controller equivalents (hold A to grab, A drop, B cancel).
- Image viewer/editor: pinch/wheel zoom, pan, rotate, crop with
  aspect presets, save / save-as. Hero open/close transitions.
- Plain-text reader and formatted Markdown viewer (immersive,
  scroll, A-/A+ font size), JSON editor (tap booleans to toggle,
  tap strings/numbers to edit via the S2 keyboard, collapsible
  tree, save with discard confirmation).
- ZIP extraction (context menu or open the archive) with Zip-Slip
  protection; FTP transfers run as background jobs with progress.
- FTP client (raw sockets): named connections stored in settings
  with PIN-encrypted passwords (honest threat model in the design
  doc). Transfers *out of* an FTP server always copy — the remote
  source is never deleted by a move. FTPS is not available in this
  build.
- Full input parity — touch, mouse (HID + S2 PadPointer,
  ZL/ZR click), keyboard, controller — with a context-sensitive
  bottom prompt bar (Kenney CC0 prompts) and custom cursors.
- Light/Dark themes, one accent colour, Inter throughout
  (Regular/Medium/SemiBold/Bold + italics), 60 fps CPU-framebuffer
  renderer at native 1080p (reference-proven present path, perf
  counters in `sdmc:/switch/FileExplorerPremium/boot.log`).

## Build

Native S2 (libounce CMake toolchain):

```powershell
.\scripts\build_s2.ps1   # MSYS2 bash + cmake --preset s2
# output: build\s2\FileExplorerPremium.nro
```

Requires the `switch-mbedtls` portlib for the in-app updater's TLS
(`pacman -S switch-mbedtls` in the devkitPro MSYS2 shell), on top of the
usual SDL2/curl-era portlibs used as S2 fallbacks.

Legacy S1 `.nro` Makefile build (devkitPro/libnx) also exists
but is **not** the supported target on S2 hardware — the
native libounce build is.

## Deploy & test on console

```powershell
nxlink -a <s2-ip> build\s2\FileExplorerPremium.nro
# or push over FTP (hbftp) to sdmc:/switch/FileExplorerPremium/
```

Test fixtures can be regenerated with `tools/gen_fixtures.py`
(sample photo, text, Markdown, JSON, ZIP) — uploaded to
`/switch/Testdir/` during development.

## Layout

- `source/` — hierarchical by category; namespaces mirror directories
  for category-owned contracts (cross-cutting `App`/`Renderer`/`Store`/
  `Theme` stay in root `fx::`):
  - `app/` — lifecycle/composition root + viewer/editor states
  - `core/` — shared foundation: types, store/settings, JSON, paths,
    theme, i18n
  - `platform/` — local fs + trash, background jobs, and `connections/`
    (provider contract in `connection.h`, FTP client + provider)
  - `render/` — CPU renderer
  - `ui/browser/` — main window (layout, sidebar, toolbar, panes, chrome)
  - `ui/input/` — pointer/touch/mouse, pad, keyboard events, drag & drop
  - `ui/sheets/` — modal sheets (confirm, menu, FTP form, settings, …)
  - `ui/viewers/` — file-handler components (image editor, text/Markdown
    reader, audio player, JSON editor)
  - `media/` — audio engine/decoders
  - `formats/` — format-handler registry, `.nro`, archive extraction
- `romfs/assets/` — Inter fonts, Kenney input prompts & cursors,
  generated glyph icons (`tools/gen_icons.py`), desktop-style file
  icons (`romfs/assets/fileicons/`, extracted desktop-style set)
- `docs/` — design-system rulebook + tokens

## License

Copyright © 2026 FerreiraPablo.

Files is free software: you can use, study, share and modify it,
including commercially, under the **GNU General Public License
v3.0** (see [`LICENSE`](LICENSE)). Attribution to FerreiraPablo
must be preserved, and any derivative work must also be licensed
under the GPL — i.e. this software, and anything built from it,
stays open source.
