# FileExplorerPremium Design System

The rulebook for FileExplorerPremium, and for every future app in this
family. Synthesised from Material Design 3, Microsoft Fluent 2,
IBM Carbon, Atlassian, and Ant Design — with a traceability table (§11)
recording what was adopted from where, and what was rejected and why.

## 1. Principles

1. **Clarity, Deference, Depth.** Content is the interface. Chrome
   recedes into translucent materials; depth appears only for floating
   layers (menus, sheets, drag ghosts).
2. **One accent, used sparingly.** Everything is white/light-grey (light
   mode) or black/dark-grey (dark mode). The accent colour marks
   selection, focus, and primary action — nothing else.
3. **Space creates meaning (Fluent/Atlassian/Carbon).** Proximity groups,
   distance separates. Hierarchy is made with size and whitespace, not
   lines and boxes.
4. **Motion is physical.** Springs, not tweens. Every animated layout
   change is interruptible and reversible mid-flight.
5. **60 fps or it doesn't ship.** No per-frame allocation in the render
   loop, GPU transforms only, pre-blurred backdrop materials.
6. **Every gesture has a twin.** Touch, mouse, keyboard, and controller
   paths reach the same actions. The bottom prompt bar always shows the
   current device's path.

## 2. Typography — Inter (locked)

Inter is the only primary UI font, in all apps of this family.

| Token | Weight | Size/leading (design px) | Use |
|---|---|---|---|
| LargeTitle | Bold | 28/34, tracking −0.02em | Sheet/screen titles |
| Title | SemiBold | 22/28, tracking −0.01em | Sidebar section headers, dialog titles |
| Headline | SemiBold | 17/22 | File/list item names |
| Body | Regular | 15/20 | Secondary text, fields |
| Label | Medium | 13/17 | Sidebar rows, toolbar buttons |
| Caption | Medium | 12/16 | Counts, subtitles, prompt bar |
| `tnum` feature | — | — | Sizes, dates, counts, progress (tabular numerals) |

- Weights permitted: Regular 400, Medium 500, SemiBold 600, Bold 700.
- Dynamic Type scale: S (0.9×) / M (1.0×) / L (1.12×) / XL (1.25×). Larger
  text reflows grids (fewer columns) instead of clipping.
- Inter is SIL OFL 1.1 — freely redistributable. Ship static instances.
- Fallback chain (missing glyphs only — CJK/emoji filenames): Inter →
  Noto Sans CJK → system fallback. Latin UI text is always Inter.

## 3. Colour tokens

Semantic tokens only; components never hardcode hex.

| Token | Light | Dark |
|---|---|---|
| `bg` | `#FFFFFF` | `#000000` |
| `bgSecondary` | `#F5F5F7` | `#1C1C1E` |
| `bgTertiary` | `#E9E9EC` | `#2C2C2E` |
| `material` (bars/sidebar) | white @ 78% alpha | `#1C1C1E` @ 82% |
| `separator` | black @ 10% | white @ 12% |
| `label` | `#1D1D1F` | `#F5F5F7` |
| `labelSecondary` | `#6E6E73` | `#AEAEB2` |
| `labelTertiary` | `#AEAEB2` | `#6E6E73` |
| `accent` (default blue) | `#007AFF` | `#0A84FF` |
| `danger` | `#FF3B30` | `#FF453A` |
| `success` | `#28A745`-family | `#30D158` |
| `selection` | accent @ 14% fill + accent ring | same |

Accent alternatives (user setting): blue `#007AFF`, purple `#BF5AF2`,
pink `#FF375F`, orange `#FF9500`, teal `#64D2FF` (dark-tuned variants).

## 4. Spacing, grid, radius

- **Spacing ramp** (Fluent 4px + Carbon/Atlassian multiples):
  `2, 4, 8, 12, 16, 20, 24, 32, 40, 48, 64, 80`. No other values.
  Small (2–8) inside components · medium (12–24) between related items ·
  large (32–80) between sections.
- **Grid:** 16 columns at expanded widths, gutter 32, margin 16
  (Carbon). Ant's 24-column raster maps the shell: sidebar ≈ 4/24,
  content ≈ 20/24.
- **Breakpoints are per-pane** (Material window-size classes adapted):
  compact pane (< 520 design px): list default, icon rail;
  medium (520–899): full sidebar, grid; expanded (≥ 900): full sidebar,
  wide grid.
- **Radius:** 8 (small controls), 12 (cells/rows), 16 (sheets/cards),
  20 (large sheets), pill (segmented/prompts). Cards use continuous-style
  corner easing — large radius, optically corrected.
- **Touch targets:** ≥ 44×44 design px everywhere.

## 5. Layout archetypes

### Shell (single pane)
Left-Right (Ant): fixed sidebar (320 design px expanded, 76 rail,
0 hidden) + dynamic content. Top app toolbar (56) carries sidebar
toggle, split switcher, search, sort, new folder, jobs, settings.
Below it, one pathbar header (52) and the file area. Bottom prompt
bar (44).

### Split view
Split switcher in the toolbar (1|2|3 panes). Entering split springs
the sidebar width to 0 and condenses the toolbar; each pane gains its
own pathbar sub-header. Panes keep independent history, view mode,
sort, selection, scroll. Dividers are draggable (touch/mouse) and
adjustable by controller; min pane width 340; ratios persist.

### Pathbar
Breadcrumb of the current location, most important segment leading,
middle-truncated when narrow. Segments are buttons (navigate to that
level). Tapping a segment navigates; tapping empty field space (or the
trailing edit affordance) opens path editing: S2 software keyboard on
console paths, inline field with
physical keyboard; invalid paths error inline, never crash.

### Sidebar
Sections: **Recents** (visited folders, deduped, newest first, cap 60),
**Favorites** (user-pinned, drag-reorder), **Locations** (SD Card),
**Network** (FTP connections by user title + status dot, Add
Connection), **Trash** pinned at the foot — a permanent drop target.
Settings entry at the very foot.

### Image viewer/editor
Full-screen. Pinch/wheel zoom, drag pan with rubber-band bounds,
double-tap zoom toggle. Rotate ±90°. Crop mode: thirds grid, corner
handles, aspect presets (Free, 1:1, 4:3, 3:2, 16:9). Non-destructive
until Save / Save As (overwrite confirms). Controller twins: L/R
rotate, sticks pan/zoom.

## 6. Components

- **File cell (grid):** 128px thumbnail zone (image thumb or large
  type icon), name (2-line, middle-truncated), optional subtitle.
  Selection: accent ring + filled check badge. Folder drop-target:
  accent wash + 1.03 scale.
- **File row (list):** 32px icon, name, kind, size (`tnum`), date
  (`tnum`) right-aligned. Selection: grey fill + check column.
- **Segmented control:** pill track, sliding thumb (spring), used for
  Grid/List and split count.
- **Sheets:** slide/fade over a dimmed scrim (black @ 35%, light mode
  uses a light scrim). Confirmations are centred sheets; forms are
  right-side panels (settings, FTP connection editor).
- **Menus:** floating material panel, 12 radius, soft shadow, 44px rows.
- **Toasts:** bottom-centre above the prompt bar, spring in, auto-
  dismiss 4s, optional action (Undo).
- **Prompt bar:** context prompts for the *last used* input device —
  Kenney Input Prompts (CC0): S2 set for controller,
  Touch set for touch, Keyboard & Mouse set for kbd/mouse. Auto-switches
  on first input of a new device.
- **Cursor:** Kenney Cursor Pack (CC0), states: arrow / point (hover) /
  open hand (draggable) / closed hand (dragging) / horizontal resize
  (dividers). OS cursor hidden.
- **Badges:** selected-count on drag ghosts (fanned stack), FTP status
  dot (accent = connected, grey = idle, amber = busy/error).

## 7. Interaction matrix

| Action | Touch | Mouse | Keyboard | Controller |
|---|---|---|---|---|
| Open | tap | double-click | Enter | A (double-tap A) |
| Select (additive) | long-press, then taps | Ctrl+click | Ctrl+Space/Arrows | Y toggles on focus |
| Range select | rubber-band drag | drag / Shift+click | Shift+Arrows | hold Y + move |
| Rubber-band | drag empty area | drag empty area + wheel scroll | — | — |
| Drag & drop | drag item (haptic lift) | drag item | Ctrl+X/C/V | hold A 300ms grab, move focus, A drop, B cancel |
| Delete | drag to trash / menu | drag to trash / Del | Delete | X → Delete to Trash |
| Rename | menu | double-click name / F2 | F2 | X → Rename |
| Back / Up | chevrons | mouse Back / Alt+↑ | Alt+← / Backspace | B / Minus? (see prompts) |
| Zoom (images) | pinch, double-tap | wheel, Ctrl+wheel | +/- | R stick / ZR+ZL |
| Select all | menu | Ctrl+A | Ctrl+A | (menu) |

Haptics: lift tick, drop confirm tick, error double-tap (S2 HD
rumble via SDL haptics where available; controller grabs tick louder).

## 8. Motion tokens

Spring model `accel = k·(target−x) − c·v`, integrated per frame.

| Token | Response | Damping | Use |
|---|---|---|---|
| snappy | 0.30s | 0.82 | segment thumbs, selection pops, checks |
| smooth | 0.45s | 0.86 | sidebar slide, split layout, sheet present |
| gentle | 0.60s | 0.90 | pane navigation cross-slide, viewer hero |
| drag | follow with lag (k lower) | 0.75 | drag-ghost trailing |

Reduce-motion setting: motion becomes 180ms crossfades only.
Shared-element transitions: grid thumbnail → viewer hero; list↔grid
morph via FLIP offsets. All animations interruptible — retargeting a
spring mid-flight is the normal path, never a restart.

## 9. Accessibility

- Dynamic Type (S/M/L/XL) with grid reflow; min target 44px.
- Focus ring: 3px accent, 2px offset, always visible for controller.
- Colour independence: status is icon+text, never colour alone.
- Reduce motion + manual Light/Dark (Auto follows console theme).
- Contrast: label tokens ≥ 4.5:1 against their backgrounds.

## 10. Performance budgets

- 16.6ms frame at 1080p docked / 720p handheld, vsync on.
- Zero heap allocation in the render loop; text/texture caches bounded
  with LRU eviction; thumbnail generation budgeted (≤2/frame).
- Materials use a pre-blurred backdrop snapshot, never per-frame blur.
- Token/texture memory ceilings enforced; largest-image decode capped
  for preview, full decode only in the editor.

## 11. Source traceability

| Rule | Source |
|---|---|
| Clarity/Deference/Depth, materials, springs, 44pt targets, Dynamic Type | Human-interface guidelines |
| Per-pane breakpoints, canonical panes, state colours | Material 3 |
| 4px ramp incl. 2/6/10 icon alignment values, proximity=rhythm | Fluent 2 |
| 8px mini-unit, 16-col grid, sizing scale, gutter 32 | Carbon |
| 8px base tokens (`space.100`…), small/medium/large ranges, optical adjustment | Atlassian |
| 24-col raster mapping, fixed-left/dynamic-right, even numbers | Ant Design |
| Inter-only typography | Project lock (this document §2) |

Rejected: Material ripple/elevation-heavy chrome (too Android for a
TV-adjacent console UI), Carbon's density (enterprise-data-table
oriented), live blur materials (GPU budget — §10), SF fonts (proprietary
licence — Inter is the OFL equivalent).

## 11a. Implementation notes (as built)

- **Renderer:** CPU shadow framebuffer at 1920×1080, logical
  1280×720 scaled ×1.5, row-span shape rasterization, stb_truetype
  Inter text (2× supersampled then box-downscaled once, cached),
  nearest/bilinear CPU texture blitting with a 1:1 memcpy-run fast
  path. Present via a persistent SDL streaming texture. Measured:
  ~60 fps in dense grid and split-3 views; perf counters (fps,
  draw ms, present ms) are in `boot.log` on the SD card.
- **Icons:** general UI glyphs are supersampled raster PNGs
  (generated by `tools/gen_icons.py`), prescaled float-bilinear per
  size bucket and tinted per context (prompts muted, not black).
  File-type icons in cells are the extracted desktop-style set
  (`romfs/assets/fileicons/`).
- **S2 controller mouse:** `padPointerInitialize`/`padPointerUpdate`
  (PadPointer) — the optical pointer appears only there, not in
  HID mouse state. ZL (left) / ZR (right) is the click while the
  cursor shows (2 s after last move); that trigger is claimed from
  normal pad actions while shown. USB/BT/plugin mice come through
  `HidMouseState` polling (per-slot change scoring). SDL mouse
  events are ignored (their coordinates are scaled incorrectly on
  this platform; HID is authoritative). Cursor textures are
  prescaled for smoothness.
- **Touch model:** drag on empty/label space scrolls; rubber-band
  selection requires long-press first, then drag. Only the
  thumbnail/icon zone counts as an item hit for touch. Overscroll
  rubber-bands (0.35 damping) and springs back to the bound ~150 ms
  after input ends. Tap on empty area clears selection. Controller:
  tap A opens on release, hold A ≥300 ms grabs for group drag.
- **Viewers:** image viewer (zoom/pan/rotate/crop/save), immersive
  plain-text and formatted Markdown readers (headings, bold/italic,
  code, lists, quotes, links), and a JSON tree editor (tap booleans,
  tap strings/numbers to edit, save/discard confirm). All viewers
  and sheets have matched open *and* close transitions (fade/slide,
  image hero shrink). ZIP extraction via minizip with Zip-Slip
  sanitisation runs as a background job.

## 12. Secrets & data honesty

Saved FTP passwords live in `settings.json` on the SD card, encrypted
with a key derived from the optional app PIN (SHA-256 based keystream,
per-connection salt). S2 has no keychain: without a PIN the storage
is obfuscation, not secrecy, and the UI says so. FTPS (explicit/implicit)
with certificate verification on by default is the transport mitigation.
Passwords are never logged. Trash items carry a `.trashinfo` sidecar
(original path, deleted time) enabling Restore; remote (FTP) deletes
are permanent after confirmation and say so.
