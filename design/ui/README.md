# ZEROOS — UI Design Mockup Suite

Status: **DESIGN INTENT** — approved visual direction for the ZEROOS shell and core apps.
Complements `docs/ZEROOS_MASTER/DESIGN_UI_UX.md` and `docs/ZEROOS_MASTER/ZEROOS_VISUAL_DESIGN_THEMES_AND_APP_SUITE.md`.

## Design Language — "Clean Custom Premium"

Character: macOS-grade premium finish + Windows 11 fluency + Android Material You color,
unified into an original ZEROOS look. Clean, calm, colorful, snappy, fully customizable — not a clone.

| Token | Value |
|---|---|
| Wallpaper | flowing vibrant gradient: electric blue → violet → coral → mint |
| Electric Blue | `#3B82F6` |
| Violet | `#8B5CF6` |
| Coral | `#EF4444` |
| Mint | `#10B981` |
| Sky | `#60A5FA` |
| Surfaces | frosted white glass (light) / charcoal-navy glass (dark), hairline borders, refined soft shadows |
| Radius | 16–24px windows/cards, pill controls |
| Icons | colorful squircle app icons, flat vector, quiet labels |
| Type | refined modern sans-serif, precise alignment, generous whitespace |

### Signature elements
- **Dynamic Capsule** — black pill, event-driven (music, timer, downloads, calls, AI tasks)
- **ZERO Bar** — centered slim taskbar: launcher, search pill, app icons, quick status, clock
- **Universal Search** — one surface for apps, files, web and AI ("Ask AI")
- **Theme Studio** — wallpaper color extraction, material/motion sliders, icon styles, live preview
- **Shelf Dock** — touch-friendly on tablet, compact on desktop

## Screen Index

| File | Screen |
|---|---|
| `01-desktop-hero.png` | Desktop hero — widgets, Files + Browser windows, ZERO Bar, Capsule |
| `02-launcher-search.png` | Launcher + Universal Search — Apps / Files / Web / AI |
| `03-theme-studio.png` | Theme Studio — customization hub (colors, material, motion, icons) |
| `04-control-center.png` | Control Center — quick toggles, sliders, notifications, Capsule |
| `05-task-view.png` | Task View — workspaces + snap layouts |
| `06-performance-terminal.png` | Performance Center + Terminal |
| `07-lock-screen.png` | Lock screen |
| `08-browser.png` | Browser — tab lifecycle states (active / idle / frozen / loading) |
| `09-settings-home.png` | Settings home |
| `10-file-manager.png` | File Manager |
| `11-desktop-dark.png` | Desktop — dark theme variant |
| `12-tablet-mode.png` | Tablet mode — split view + shelf dock + stylus |
| `13-game-mode.png` | Game Mode HUD — FPS, Turbo, capture, Capsule recording |
| `14-music-capsule.png` | Music app + Dynamic Capsule states sheet |
| `15-ai-assistant.png` | ZERO AI Assistant — summarize/translate/explain, on-device pill |

## Notes

- Mockups express design intent; implementation lives in `userspace/desktop`.
- Every surface must define light/dark, reduced-motion and low-resource variants per
  `DESIGN_UI_UX.md` acceptance rules. Color is never the sole status indicator.
- Dynamic Capsule idle state has no continuous render loop — see
  `ZEROOS_ZERO_RENDER_IDLE_ARCHITECTURE.md`.

## Implementation (designer + developer bridge)

The mockups are implemented as code, not pictures:

| Module | Role |
|---|---|
| `userspace/desktop/theme.h/.c` | design tokens: palette, surfaces, radii, spacing, color math |
| `userspace/desktop/draw.h/.c` | software raster: AA rounded rects, pills, gradients, glows, text, 12 vector icons |
| `userspace/desktop/paint.h/.c` | shell components: wallpaper, glass, window chrome, ZERO Bar, Dynamic Capsule, chips, toggles, sliders |

- `make ui-render` paints screen frames with the real stack into `design/ui/rendered/`
  (host preview; `tools/ui_render.c` + `tools/ppm2png.py`).
- `make desktop-check` compiles every module twice (hosted + freestanding) and runs the
  unit suites — token values from this README are pinned in `tests/test_theme.c`.
- Font: `userspace/include/zeroos/font8x8.h`, glyph rows are **bit 0 = leftmost**.
