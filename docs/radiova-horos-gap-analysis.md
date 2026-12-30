# Radiova ↔ Horos gap analysis

Date: 2026-12-18 (revised after 30/30 ToolMode parity)  
Evidence: Horos `MainMenu.xib`, `Viewer.xib`, Horos resource inventory, and the current Radiova Qt implementation.

Status legend:

- **Implemented** — exists and is covered by the current prototype.
- **Partial** — visible or scaffolded, but incomplete or not clinically/PACS verified.
- **Missing** — present in Horos but not yet represented in Radiova.
- **Not applicable parity** — macOS/platform-specific Horos behavior that should be deliberately redesigned for cross-platform Radiova.

## Current Radiova baseline

### Implemented

| Area | Current Radiova capability |
|---|---|
| Desktop shell | Qt 6 cross-platform main window, menus, toolbar, status bar |
| **All 30 Horos ToolModes** | WL/WW, Move, Zoom, Rotate, Stack/Cine, Length, Rectangle, 3D Rotate, MPR Crosshair, Oval, Open/Closed Polygon, Angle, Text, Arrow, Pencil, 3D Point, 3D Cut, 3D Camera/Fly-through, HU Probe, Brush, Bone Removal, Fusion WL/WW, Repulsor, Layer ROI, ROI Selector, Perpendicular Axis, Dynamic/Cobb Angle, Curved ROI (CPR), TT-TG |
| **3D MPR** | 3-pane orthogonal reslice, per-pane oblique tilt (Horos angleMPR), fiducial, CPR→straightened window, WL tool, slabs, CLUTs |
| **3D Volume** | GPU raycast (vtkSmartVolumeMapper), 6 presets, shift, crop box, scissor lasso cut, bone removal, fly-through, undo/restore, HiDPI-adaptive render |
| **Fusion** | second-series overlay + opacity slider + Fusion WL drag + Layer-ROI lens |
| **DICOM metadata editor** | GDCM write-back, 9 fields, find/replace, .radiova-bak backups |
| Desktop shell | Qt 6 cross-platform main window, menus, toolbar, status bar |
| DICOM import | Import files/folders, recursive scanning, drag/drop, command-line paths |
| Local index | SQLite persistence of series and files |
| Study list | Dense Horos-like database table, search/filter, source/album sidebar structure |
| Preview | Series thumbnail matrix, black image preview, slice slider |
| Decode | GDCM grayscale/color decode, multi-frame instances, rescale slope/intercept, MONOCHROME1 inversion, DICOM default window values |
| 2D navigation | Slice slider, mouse-wheel scrolling, previous/next keyboard shortcuts |
| 2D manipulation | Window width/level dragging, pan, zoom, rotate, reset |
| Cine | Playback, loop control, adjustable images/second |
| Measurement | Calibrated length measurement using DICOM pixel spacing; clear measurements |
| Export | Export current frame as PNG/JPEG |
| PACS | C-ECHO, study-level C-FIND, study-level C-MOVE scaffold with temporary local receiver port |
| Branding | Radiova application icon/name and Horos-like database/viewer layout |

### Partial / not yet dependable

| Area | Gap |
|---|---|
| PACS query/retrieve | Compiles, but has not been validated against a real PACS. C-MOVE depends on correct remote AE configuration and does not yet provide transfer progress/error recovery. |
| Database model | Series-centric rather than Horos' full patient/study/series/album hierarchy. |
| Albums/sources | Horos-like visual structure exists, but smart albums, editable albums, CD/DVD sources, PACS source nodes, and activity monitoring are not functional. |
| Measurements | Only length lines. No area, angle, statistics, persistence, editing, or ROI manager. |
| Export | Only current-frame raster export. No DICOM export, movie export, batch export, reports, print, burn, email, or anonymized export. |
| Query/retrieve dialog | Functional scaffold, but still uses the older dark Radiova style rather than the Horos light workstation style. |

## Major Horos features Radiova does not yet have

### 1. Database, albums, and study management

| Status | Horos feature |
|---|---|
| Missing | Multiple database folders: create/open/rebuild database folders |
| Missing | Editable albums and smart albums with rules |
| Missing | Save/import/create default albums |
| Missing | History drawer and album/source drawers as fully functional panels |
| Missing | Merge selected studies |
| Missing | Delete selected exams with database/media consistency handling |
| Missing | Study locking, report status, comments fields, custom metadata columns |
| Missing | Metadata editor/inspector |
| Missing | Rebuild entire database, rebuild SQL index, rebuild selected thumbnails |
| Missing | Copy linked files into database folder |
| Missing | Search scopes by individual metadata fields and modality filter UI |
| Missing | Recent studies menu |

**Priority:** high. These are core workstation behavior and should come before advanced rendering.

### 2. Import and file-format coverage

| Status | Horos feature |
|---|---|
| Partial | Broad DICOM transfer-syntax coverage. Radiova uses GDCM but has not yet been matrix-tested against JPEG, JPEG-LS, JPEG 2000, RLE, MPEG, encapsulated PDF, or compressed multiframe variants. |
| Missing | Import image from URL |
| Missing | Import raw data with manual dimensions/format |
| Missing | Non-DICOM image import as database objects |
| Missing | DICOM structured-report/object-aware import behavior |
| Missing | DICOMDIR/media import workflow |
| Missing | Import conflict resolution, duplicate handling, linked-file modes |

**Priority:** high for diagnostic interoperability.

### 3. Export, print, burn, reports, and sharing

| Status | Horos feature |
|---|---|
| Missing | Export to DICOM network node / C-STORE SCU |
| Missing | Export to DICOM files with compression/options |
| Missing | Export movie/QuickTime-style cine files |
| Missing | Batch JPEG/TIFF/raw export |
| Missing | Export displayed database list |
| Missing | Email/Photos-style sharing equivalents |
| Missing | CD/DVD burning with embedded viewer/media structure |
| Missing | DICOM print and desktop print/page setup |
| Missing | Report creation, editing, deletion, PDF conversion, DICOM PDF conversion |
| Missing | 3D surface/model export formats |

**Priority:** very high. C-STORE and DICOM file export are especially important for a usable PACS workstation.

### 4. DICOM networking and PACS infrastructure

| Status | Horos feature |
|---|---|
| Partial | Manual query/retrieve |
| Missing | Persistent PACS node manager |
| Missing | DICOM listener/Storage SCP service independent of a single retrieval operation |
| Missing | Auto query/retrieve and refresh |
| Missing | Query selected patient directly from database |
| Missing | PACS-on-demand partial retrieval and retrieval status |
| Missing | Abort incoming DICOM processes |
| Missing | Network logs/transfer activity UI |
| Missing | Routing rules and sharing destinations |
| Missing | TLS/secure DICOM configuration |
| Missing | WADO/web retrieval options |
| Missing | C-STORE send |
| Missing | Association diagnostics, transfer-syntax negotiation visibility, retry/queueing |

**Priority:** very high. This is the most important incomplete infrastructure after core viewing.

### 5. 2D diagnostic viewer behavior

| Status | Horos feature |
|---|---|
| Implemented | Basic slice navigation, cine, WL/WW, pan/zoom/rotate/reset |
| Missing | Next/previous series and next/previous patient keyboard/window workflow |
| Missing | Series list/window management |
| Missing | Actual-size and no-rescale scale modes |
| Missing | Sort by instance number or slice location, ascending/descending |
| Implemented | Flip horizontal/vertical |
| Missing | Calibrate resolution manually |
| Missing | 3D position panel |
| Missing | Navigator panel |
| Missing | Flip/revert series |
| Missing | VOI LUT support |
| Missing | DICOM overlay display controls |
| Missing | Full metadata panel/window |
| Missing | RGB↔grayscale channel conversion |
| Missing | Annotation levels: none/graphics/basic/full/plugin-only |
| Missing | Cross-reference lines |
| Missing | Window/level presets editor and CLUT/opacity controls |
| Missing | Image tiling layouts from 1×1 through 4×4 |
| Missing | Window tiling rows/columns and workspace save/restore |
| Missing | Workspace state as DICOM SR |
| Missing | Propagate settings between series and sync series by slice position/ID |
| Implemented | Key-image marking |

**Priority:** very high. These are the core radiologist-efficiency features.

### 6. Measurements, ROI tools, and segmentation

| Status | Horos feature |
|---|---|
| Implemented | Length measurement only |
| Implemented | Angle, dynamic angle, Cobb angle; rectangle, oval, polygon, open polygon, point, text, arrow, pencil/brush ROIs; select/move/edit/delete interactions |
| Missing | ROI persistence in database/files |
| Missing | ROI import/export |
| Missing | ROI manager, rename, info, grouping, locking, thickness, font/display controls |
| Missing | ROI statistics: mean, min, max, standard deviation, area, volume |
| Missing | ROI histogram |
| Missing | ROI volume computation and missing-slice interpolation |
| Missing | ROI propagation across slices/series |
| Missing | Set pixel values inside ROI |
| Missing | Grow-region 2D/3D segmentation |
| Missing | Brush erosion/dilation/opening/closing and polygon conversion/merge |
| Missing | Layer creation from ROI |

**Priority:** very high. Diagnostic reading requires more than length measurement.

### 7. Enhancement, fusion, dynamic analysis, PET/SUV

| Status | Horos feature |
|---|---|
| Missing | Convolution filters and custom kernels |
| Missing | Subtraction mask workflow, pixel shifting, brightness/contrast/sum controls |
| Missing | PET/SPECT–CT fusion and blending controls |
| Missing | SUV conversion/display |
| Missing | Flatten fused image |
| Missing | CLUT/fusion opacity management |
| Missing | Key-image marking/navigation and DICOM SC key-image creation |

**Priority:** medium-high after basic diagnostic tools.

### 8. MPR, thick slab, CPR, and 3D

| Status | Horos feature |
|---|---|
| Implemented | Orthogonal 3D MPR w/ per-pane oblique tilt; Curved MPR/CPR; thick slab MIP/MinIP/Mean; MIP/MinIP/volume rendering; 3D orientation presets; basic fly-through; scissor editing + 6 presets |
| Missing | Surface rendering; endoscopy window w/ path editing; stereo display; VR CLUT editor |
| Missing | Fly-through path creation/editing |
| Missing | Stereo/advanced display modes |
| Missing | 3D rendering quality/interpolation/ lighting/cropping controls |

**Priority:** high as Phase 3, but only after the 2D diagnostic core is solid.

### 9. Clinical/specialty workflows

| Status | Horos feature |
|---|---|
| Missing | Calcium scoring |
| Missing | PET/CT workflows |
| Missing | Structured report viewing/editing |
| Missing | Cardiac/time-series analysis and plotting |
| Missing | ROI volume analysis workflows |
| Missing | Modality-specific hanging protocols |

**Priority:** medium; depends on the 2D/ROI/MPR foundation.

### 10. Web, portal, plugins, and enterprise features

| Status | Horos feature |
|---|---|
| Missing | Built-in web server and portal |
| Missing | Web users, permissions, password/share-token workflows |
| Missing | Remote study access/sharing |
| Missing | Plugin manager and Horos/OsiriX plugin API compatibility |
| Missing | Image filter/ROI/database plugin categories |
| Missing | Audit logging and enterprise administration controls required for clinical deployment |

**Priority:** later enterprise phase, except audit/security controls which should be designed early.

### 11. Privacy, security, and anonymization

| Status | Horos feature |
|---|---|
| Missing | Anonymization dialog/templates/custom DICOM tag rules |
| Missing | Export-time anonymization |
| Missing | Patient identity reconciliation tools |
| Missing | Secure deletion/audit trails |
| Missing | TLS/certificate management |
| Missing | Access control and user accountability |

**Priority:** high for clinical use even if not needed for the prototype.

## Recommended implementation order

### Next milestone — make the 2D workstation genuinely useful

1. Persistent PACS node manager and always-on Storage SCP.
2. Validate C-ECHO/C-FIND/C-MOVE against a real or local test PACS.
3. C-STORE export/send.
4. DICOM file export and batch JPEG/TIFF export.
5. ROI foundation: selectable/movable/deletable vector ROI objects.
6. Rectangle, oval, angle, polygon, text, arrow, and ROI statistics.
7. Sort by slice location/instance number, flip horizontal/vertical, fixed rotation.
8. Next/previous series/patient and proper multi-series synchronization.
9. Metadata panel and full annotation controls.
10. Tiled image layouts at least 1×1, 1×2, 2×1, 2×2.

### Following milestone — diagnostic depth

1. ROI persistence, ROI manager, histograms, propagation.
2. WW/WL presets and CLUTs.
3. Key images.
4. Anonymization templates.
5. DICOM print/report export.
6. Local auto query/retrieve rules and network activity log.
7. Convolution filters/subtraction.

### Advanced milestone

1. Orthogonal MPR and thick slab.
2. Volume rendering/MIP/surface rendering.
3. PET/SUV/fusion.
4. Segmentation/grow-region/brush ROI operations.
5. CPR/endoscopy/fly-through.
6. Web portal/plugin system.

## Immediate product conclusion

Radiova currently reproduces the **visual shell and basic 2D-reading interaction model** of Horos, but it is still far from Horos feature parity. The largest functional gaps are not cosmetic: they are ROI measurements, reliable PACS infrastructure, DICOM export/send, image tiling/synchronization, metadata control, and MPR/3D reconstruction.
