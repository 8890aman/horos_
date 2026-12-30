# Radiova UI direction

Generated: 2026-12-15

Radiova should feel like a Horos-class diagnostic workstation, not a web dashboard. The interface is dense, keyboard-driven, multi-window, and image-first. Radiova branding appears through the logo, navy/chrome colors, orange active states, icons, splash screen, about dialog, reports, and installer — not by reducing clinical workspace density.

![Radiova logo](../branding/radiova-logo.jpg)

## Design tokens

### Color

| Token | Value | Use |
|---|---:|---|
| `brand.navy` | `#022346` | Primary application chrome, database sidebar, headers, primary navigation |
| `brand.navy.deep` | `#011C3C` | Pressed/active chrome states, dark panels, window title bars |
| `brand.orange` | `#FA700B` | Active tool, selected series accent, primary action, measurement highlights |
| `neutral.blueGray` | `#96A4B0` | Secondary labels, inactive icons, separators |
| `neutral.background` | `#FCFCFC` | Database/content backgrounds |
| `viewer.black` | `#050708` | Diagnostic image viewport background |
| `viewer.panel` | `#101923` | Viewer-side panels and floating tool palettes |
| `state.success` | `#2E9E6B` | Successful DICOM transfers/checks |
| `state.warning` | `#D99A22` | Missing data, warnings, partial retrieval |
| `state.error` | `#C64040` | Failed transfers, unreadable files, destructive actions |
| `state.info` | `#3D7CC9` | Informational transfer/progress states |

### Typography

Use one highly legible sans family across the application. Recommended: Inter or Noto Sans, with monospace fallback for measurements/logs.

- Window titles/panel headings: 13–15 px, semibold
- Toolbar/control labels: 11–12 px, medium
- Tables/database lists: 12–13 px, regular
- Measurement/overlay text: configurable, default 11–12 px
- DICOM metadata/log text: monospace 11–12 px

### Shape and spacing

- Clinical controls use compact rectangular geometry, not marketing-style large rounded cards.
- Toolbar buttons: 28–32 px high.
- Dense table rows: 22–26 px.
- Viewer panels: dark, low-gloss, minimal borders.
- Orange is reserved for selected/active/primary states; it must not decorate every surface.

---

## Application shell

Radiova uses a native desktop menubar plus optional in-window toolbar.

```text
Radiova  File  Network  Edit  Format  2D Viewer  3D Viewer  ROI  Plugins  Recent Studies  Window  Help
```

Core shell behavior:

- macOS uses the system menu bar.
- Windows/Linux use the equivalent Qt menu bar.
- Keyboard shortcuts remain visible in menus.
- Viewers can detach into separate windows across monitors.
- Database and viewer windows can be tiled/restored as workspaces.

---

## Screen 1 — Database browser

This is the closest equivalent to the Horos database window.

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ Radiova logo │ Search patient, study, accession… │ Import │ Q/R │ Send  │
├───────────────┬──────────────────────────────────────────────────────────┤
│ SOURCES       │ Patients / Studies / Series table                       │
│ ▸ Local DB    │ ┌────────────┬─────────┬────────┬───────┬─────────────┐ │
│ ▸ CD/DVD      │ │ Patient    │ Date    │ Modal. │ Imgs  │ Status      │ │
│ ▸ PACS nodes  │ ├────────────┼─────────┼────────┼───────┼─────────────┤ │
│ ▸ Shared DB   │ │ ^ filtered │ columns │ dense  │ table │ rows        │ │
│               │ └────────────┴─────────┴────────┴───────┴─────────────┘ │
│ ALBUMS        │                                                          │
│ + Add album   │ Series thumbnails                                       │
│ + Smart album │ [thumb] [thumb] [thumb] [thumb] [thumb] [thumb]          │
├───────────────┴──────────────────────────────────────────────────────────┤
│ Transfer activity │ Incoming DICOM │ Errors │ Background tasks           │
└──────────────────────────────────────────────────────────────────────────┘
```

Visual treatment:

- Left source/album rail uses `brand.navy` with white text.
- Selected source/album uses a thin orange left edge or orange row highlight.
- Main table uses white/light neutral background for scanability.
- Series thumbnails sit on dark neutral cards because they are imaging content.
- Import, Query/Retrieve, Send, Burn, Export are direct toolbar actions.

Important states:

- Empty database teaches the user to import DICOM files or connect to PACS.
- Import/retrieval progress appears in a bottom activity strip, not as a blocking modal unless user action is required.
- Unreadable/partial/remote-on-demand studies need distinct row states.

---

## Screen 2 — 2D diagnostic viewer

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ Series nav │ WL/WW │ CLUT │ Opacity │ Tools │ Tiling │ Sync │ 3D │ Export│
├───────┬──────────────────────────────────────────────────────────┬───────┤
│Series │ ┌──────────────────────┬──────────────────────┐          │Inspector
│list   │ │                      │                      │          │/ key  │
│thumb  │ │  image viewport      │  image viewport      │          │images │
│panel  │ │  black background    │  black background    │          │/ ROI  │
│       │ │  overlay text        │  measurement overlay │          │summary│
│       │ ├──────────────────────┼──────────────────────┤          │       │
│       │ │  image viewport      │  image viewport      │          │       │
│       │ └──────────────────────┴──────────────────────┘          │       │
├───────┴──────────────────────────────────────────────────────────┴───────┤
│ slice position │ cine controls │ WW/WL values │ zoom │ patient/study info │
└──────────────────────────────────────────────────────────────────────────┘
```

Viewer behavior:

- Image content owns the screen; panels recede.
- Active viewport has a subtle orange border, not a heavy glow.
- Measurement/annotation defaults use orange or high-visibility yellow-orange.
- Patient identifying overlay text follows configurable privacy-preserving annotation presets.
- Tool palettes are compact floating/docked panels like Horos, not modal dialogs.
- Cross-reference lines, CLUT bar, scale bar, orientation labels, and measurement overlays remain visible but unobtrusive.

Primary tool strip order should mirror Horos muscle memory:

1. WL/WW
2. Move
3. Zoom
4. Rotate
5. Length
6. Angle
7. Rectangle
8. Oval
9. Text
10. Arrow
11. Polygon
12. Pencil/brush
13. Next/series navigation

---

## Screen 3 — MPR / reconstruction viewer

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ MPR type │ Thick slab │ Mode MIP/Mean/MinIP │ WL/WW │ CLUT │ Export      │
├──────────────────────┬──────────────────────┬───────────────────────────┤
│ Axial                │ Coronal              │ Sagittal / Oblique        │
│                      │                      │                           │
├──────────────────────┴──────────────────────┴───────────────────────────┤
│ thickness mm │ slice interval │ rotation/batch export │ sync zoom         │
└──────────────────────────────────────────────────────────────────────────┘
```

- Three orthogonal viewports remain visible where possible.
- Plane handles/crosshairs use differentiated colors with high contrast.
- Thick-slab controls are immediate controls, not buried preferences.
- Export DICOM/movie actions stay in the toolbar.

---

## Screen 4 — 3D volume/surface/endoscopy

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ VR │ MIP │ Surface │ Endoscopy │ Presets │ Scissors │ Shading │ Export   │
├───────────────┬──────────────────────────────────────────────┬───────────┤
│ Preset list   │                                              │ Rendering │
│ - Bone        │                                              │ controls  │
│ - Soft tissue │        large 3D rendering viewport           │ - engine  │
│ - Vascular    │                                              │ - shading │
│               │                                              │ - opacity │
│               │                                              │ - clipping│
├───────────────┴──────────────────────────────────────────────┴───────────┤
│ camera/path controls │ fly-through timeline │ rotation/movie export      │
└──────────────────────────────────────────────────────────────────────────┘
```

- 3D viewport remains black/near-black.
- Rendering controls are grouped in a right inspector.
- Presets are fast to apply and save.
- Fly-through path editing gets a timeline/path strip at the bottom.
- Export surface/movie/DICOM actions use clear clinical labels.

---

## Screen 5 — DICOM Query/Retrieve

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ Query / Retrieve                                            [keep on top] │
├──────────────────────────────────────────────────────────────────────────┤
│ Patient name │ Patient ID │ Accession │ Birthdate │ Modality │ Date       │
│ DICOM nodes list / priority order                                      │
├──────────────────────────────────────────────────────────────────────────┤
│ Results table: patient, ID, description, modality, images, date, source  │
├──────────────────────────────────────────────────────────────────────────┤
│ [Query] [Retrieve] [Verify] [Auto QR] [Settings]       status/progress   │
└──────────────────────────────────────────────────────────────────────────┘
```

- Dense table, keyboard-friendly, visible retrieve destination.
- Node health/TLS status is visible.
- Failed/partial retrieval states are explicit.

---

## Screen 6 — Preferences

Horos has many preferences; Radiova should use a stable left-navigation preferences window.

Sections:

1. General
2. Database
3. Viewer
4. 3D
5. DICOM listener
6. DICOM nodes/locations
7. Auto-routing
8. PACS On-Demand
9. PET/NM
10. Hanging protocols
11. Hotkeys
12. Annotations
13. CD/DVD/media
14. DICOM print
15. Web sharing/API
16. Plugins
17. Security/privacy

Use consistent form rows, searchable preferences, and dangerous-action confirmation. No vertically overloaded single scrolling page.

---

## Radiova-specific visual rules

- Use the full Radiova wordmark on the splash screen, about dialog, installer, and reports.
- Use a simplified circular scanner/icon mark derived from the logo for application icons and toolbar identity.
- Never place the large colorful wordmark inside diagnostic image viewports; it distracts from image interpretation.
- Navy belongs to chrome and navigation. Orange belongs to active state, primary action, and measurement emphasis.
- Diagnostic viewers stay dark. Database/preferences can be lighter for readability.
- Preserve Horos workflow familiarity first; modernize spacing, icon quality, state feedback, and accessibility without rearranging core clinician muscle memory.

---

## Accessibility and clinical usability requirements

- Keyboard navigation for database tables, viewer tools, Q/R, and preferences.
- Visible focus states on all platforms.
- Measurement text scaling independent of image zoom.
- High-contrast overlay option.
- Color-independent status cues for transfer success/failure.
- Undo/confirmation behavior for destructive operations.
- No diagnostic action should depend only on orange hue; pair color with icon/text/state.
