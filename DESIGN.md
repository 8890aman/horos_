# Design

<!-- visual authority for the Radiova Horos-parity workbench -->

## Direction

Radiova uses the Horos/OsiriX desktop workstation visual model: light neutral macOS-Aqua-inspired chrome, dense tables, narrow source/thumbnail columns, black diagnostic image surfaces, blue system selection in database lists, and restrained Radiova identity marks. This is an Operate surface. Familiarity, scanability, and image dominance outrank expressive branding.

## Canonical References

- Horos database window evidence: `Horos/Resources/en.lproj/MainMenu.xib`, especially the `Local Database` window.
- Horos 2D viewer evidence: `Horos/Resources/en.lproj/Viewer.xib`.
- Rendered Horos tutorial references in `/tmp/horos-ui-reference/page-02.png` and `/tmp/horos-ui-reference/page-03.png` during this session.

## Layout Rules

### Database browser

- Light neutral window and toolbar, never a dark marketing-style shell.
- Narrow left source/albums/activity column, approximately 180-200 px.
- Main upper region is a dense multi-column study outline/table.
- Bottom region is a large black preview viewport with local series navigation; it is not a horizontal filmstrip-only strip.
- Table columns follow Horos ordering where metadata exists: Patient name, Report, Lock, Patient ID, Age, Accession Number, Study Description, Modality, ID, Comments, Status, Date Acquired, # im, # series, Date Added, Date Opened, Referring Physician, Performing Physician, Institution, Albums, Date of Birth.
- Database selection uses system blue, not orange.

### 2D viewer

- Light neutral toolbar at the top.
- Slice slider is a thin strip directly below the toolbar and above the image, not a bottom transport bar.
- Narrow thumbnail column at the left, approximately 110 px, with a small `Comparatives` control.
- Image area is black and dominant.
- Overlay text uses radiology-workstation conventions and remains unobtrusive.

## Color Tokens

- Window chrome: `#ececec` / `#f4f4f4`
- Toolbar: `#e7e7e7`
- Separator/grid: `#c8c8c8`
- Source list background: `#e9e9e9`
- Table background: `#ffffff`
- Alternating table row: `#f4f7fb`
- Table selection: `#2f66c4` with white text
- Image surface: `#000000`
- Viewer thumbnail panel: `#eeeeee`
- Radiology measurement accent: `#37d67a` orHoros-like green
- Radiova accent reserved for identity and small selected thumbnail treatment: `#fa700b`

## Typography

Use the platform UI sans font. Dense data rows use 10-12 px equivalents. No display typography in workflow chrome.

## Component Rules

- Buttons and controls are plain desktop controls with compact padding.
- Disabled tools remain visible but visually dimmed.
- No decorative shadows, cards, gradients, or dark sidebar branding panels in the workstation windows.
- Radiova logo may appear in a compact source pane identity area, but it must not dominate clinical workflow space.
