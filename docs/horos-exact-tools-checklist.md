# Exact Horos Tools & Parity Master Checklist (Radiova)

Extracted directly from Horos source (`Horos/Sources/DCMView.h`, `Horos/Sources/ViewerController.m`, `Horos/Sources/BrowserController.m`, `Horos/Resources/en.lproj/Viewer.xib`, and `Horos/Resources/en.lproj/MainMenu.xib`).

Legend:
- `[x]` Implemented in Radiova
- `[~]` Partial / scaffolded in Radiova
- `[ ]` Not yet implemented in Radiova

---

## 1. Exact Horos Mouse & ROI Tools (`ToolMode` enum in `DCMView.h`)

Every single interactive tool mode in Horos (`tWL` = 0 through `tTAGT` = 29):

| # | Horos Enum | Tool Name | Radiova Status | Notes |
|---:|---|---|---|
| 0 | `tWL` | Window Width / Window Level (WL/WW) | `[x]` | Dragging + cached RAM re-windowing |
| 1 | `tTranslate` | Move / Pan | `[x]` | Left-drag in Move mode or middle-drag |
| 2 | `tZoom` | Zoom | `[x]` | Drag / right-drag / Ctrl+wheel |
| 3 | `tRotate` | Rotate | `[x]` | Continuous free-angle drag (0-360) + 90 quick button |
| 4 | `tNext` | Stack / Scroll / Animate | `[x]` | Wheel + slider + cine playback |
| 5 | `tMesure` | Length Measurement | `[x]` | Calibrated in mm via `(0028,0030)` |
| 6 | `tROI` | Rectangle ROI | `[x]` | Area (mm2) + HU Mean/SD/Min/Max; resize/edit handles pending |
| 7 | `t3DRotate` | 3D Rotate (3D/MPR windows) | `[x]` | VTK trackball camera orbit in VolumeRenderWindow |
| 8 | `tCross` | 2D/3D Crosshair / MPR Reslice Axis | `[x]` | Linked crosshairs in MprWindow (3-pane) |
| 9 | `tOval` | Oval / Ellipse ROI | `[x]` | Area (mm2) + HU Mean/SD/Min/Max; edit handles pending |
| 10 | `tOPolygon` | Open Polygon (Curved Length) | `[x]` | Click vertices, double-click ends; calibrated length |
| 11 | `tCPolygon` | Closed Polygon ROI | `[x]` | Area (mm2); vertex editing & HU stats pending |
| 12 | `tAngle` | Angle Measurement (3-point) | `[x]` | Click or drag arms; rubber-band preview, vertex arc, live label, draggable label |
| 13 | `tText` | Text Annotation | `[x]` | Inline on-image editor; draggable label |
| 14 | `tArrow` | Arrow Annotation | `[x]` | Drag tail->head; label editor at tail; draggable label |
| 15 | `tPencil` | Pencil / Freehand ROI | `[x]` | Brush stroke closes on release; filled freehand ROI + area + HU stats |
| 16 | `t3Dpoint` | 3D Point / Fiducial | `[x]` | Toggle in MPR; click any pane sets fiducial projected into all 3 views |
| 17 | `t3DCut` | 3D Scissor / Cut Tool | `[x]` | Freehand lasso scissor + crop box in VolumeRenderWindow (Cut In/Out, undo) |
| 18 | `tCamera3D` | 3D Camera / Fly-Through | `[x]` | VR fly-through: speed slider, auto camera advance, orbit restore |
| 19 | `t2DPoint` | 2D Point ROI (Pixel / HU Probe) | `[x]` | Single-click crosshair + (x,y) + HU value |
| 20 | `tPlain` | Brush / Plain Mask ROI | `[x]` | Freehand closed mask + HU stats |
| 21 | `tBonesRemoval` | Bone Removal (3D/CT) | `[x]` | VR threshold strip: voxels > HU slider nulled; undo/toggle restore |
| 22 | `tWLBlended` | Blended / Fusion WL/WW | `[x]` | Second-series overlay w/ own WL/WW + opacity; Fusion WL drag tool |
| 23 | `tRepulsor` | Repulsor (ROI Contour Push) | `[x]` | Brush-radius contour push; rect/oval auto-polygonize |
| 24 | `tLayerROI` | Layer ROI | `[x]` | Lens rect: shows fusion @100% or inverted image inside |
| 25 | `tROISelector` | ROI Selector / Multi-Select | `[x]` | Click-select, move, handle-resize, Delete, Esc; works on measurements too |
| 26 | `tAxis` | Perpendicular Lines / Axis | `[x]` | 3 clicks, dual perpendicular diameters (mm) |
| 27 | `tDynAngle` | Dynamic Angle (4-point / Cobb) | `[x]` | 4 clicks or 2 drags; intersection arc + live label |
| 28 | `tCurvedROI` | Curved ROI / CPR Path | `[x]` | Axial path clicks; straightened "Curved MPR" window |
| 29 | `tTAGT` | TA-GT Distance (Knee/Ortho) | `[x]` | 4 clicks; TT-TG mm via tangent projections |

---

## 2. Exact Horos Database Window Toolbar (`BrowserController.m`)

### Default Toolbar Order in Horos
- `[x]` **Import** (`Import.pdf`) — Import Files / Import Folder / Drag & Drop
- `[ ]` **Export** (`Export.pdf`) — Export selected study/series to DICOM files
- `[ ]` **Mail** (`Mail.icns`) — Share/email JPEG/anonymized snapshot
- `[ ]` **Export Movie / QuickTime** (`QTExport.pdf`) — Export series as MP4/MOV
- `[~]` **Query / Retrieve** (`QueryRetrieve.pdf`) — C-ECHO / C-FIND / C-MOVE dialog (needs real PACS verification)
- `[ ]` **Send (C-STORE)** (`Send.pdf`) — Send study/series to DICOM node
- `[ ]` **Anonymize** (`Anonymizer.pdf`) — Tag-rule anonymization & save/export
- `[ ]` **Burn CD/DVD** (`Burner.icns`) — Burn DICOMDIR + media
- `[ ]` **DICOM Meta-Data (XML)** (`XML.icns`) — Full searchable DICOM tag inspector
- `[ ]` **Delete / Trash** (`trash.icns`) — Remove selected study/series from database
- `[ ]` **Viewers / Tile Windows** (`windows.tif`) — Arrange open viewer windows
- `[x]` **2D Viewer** (`Viewer.pdf`) — Open selected study/series in 2D Viewer
- `[ ]` **Open Key Images & ROIs** (`ROIsAndKeys.tif`) — Open only marked key/ROI slices
- `[ ]` **Movie / Cine** (`Movie.pdf`) — Quick cine preview
- `[ ]` **Report** (`Report.icns`) — Open/create/convert study report (PDF / DICOM PDF)
- `[ ]` **Time Interval Filter** (`TimeInterval`) — None / 1h / 6h / 12h / 24h / Today / 7d / 1m / Custom
- `[ ]` **Modality Filter** (`ModalityFilter`) — All / CT / MR / PT / US / CR / DX / MG / NM / XA / RF / SR...
- `[x]` **Search** (`Search`) — Live filter across study columns (field-specific scope selector pending)

### Additional Database Toolbar & Sidebar Features
- `[ ]` **Export ROIs & Key Images** (`ExportROIAndKeyImages.tif`)
- `[ ]` **Open Key Images Only** (`Keys.tif`) / **Open ROIs Only** (`ROIs.tif`)
- `[~]` **Albums & Smart Albums** — Built-in list displayed; rule-based filtering & custom album creation pending
- `[~]` **Sources Tree** — Local Database / CD-DVD / PACS Nodes displayed; live PACS node list & media mount pending
- `[~]` **Activity Panel** — Displayed; live C-STORE/C-MOVE transfer progress & abort pending
- `[x]` **Study Grouping** — One row per study (`# im`, `# series`), series thumbnails below

---

## 3. Exact Horos 2D Viewer Window Toolbar (`ViewerController.m`)

### Default Toolbar Order in Horos
- `[ ]` **Database Window** (`DatabaseWindow.icns`) — Bring Local Database to front
- `[ ]` **Windows Tiling** (`WindowsTiling`) — Tile multiple viewer windows (rows × cols)
- `[ ]` **Series Popup / Image Tiling** (`SeriesPopup`) — 1×1, 1×2, 2×1, 2×2, up to 4×4 tiling
- `[ ]` **Annotations Level** (`Annotations`) — None / Graphics Only / Basic / Full / Cross-Reference Lines
- `[ ]` **Patient Switcher** (`Patient`) — Next / Previous patient
- `[x]` **Mouse / ROI Tools** (`Tools`) — WL/WW, Move, Zoom, Rotate, Stack, Length, Angle, Rect, Oval, Text, Arrow, Polygon, Brush
- `[ ]` **WL/WW & CLUT & Opacity Presets** (`WLWW`) — CT presets (Lung, Bone, Brain, Abdomen, Angio), custom presets, CLUTs
- `[ ]` **3D / MPR Reconstruction Menu** (`Reconstruction`) — 2D Orthogonal MPR, 3D MPR, 3D Curved-MPR, 3D MIP, 3D VR, 3D SR, 3D Endoscopy
- `[ ]` **Orientation** (`Orientation`) — Axial / Coronal / Sagittal / Flip H / Flip V / 90° / 180°
- `[ ]` **Fusion / Blending** (`Fusion`) — PET/CT & SPECT/CT fusion overlay & percentage slider
- `[~]` **Export Frame / Movie** (`QTExport.pdf`) — Single-frame PNG/JPEG works; movie & DICOM export pending
- `[ ]` **Sync Series** (`Sync.pdf`) — Synchronize slice position across open viewers
- `[ ]` **Propagate Settings** (`PropagateSettings`) — Propagate WL/WW, zoom, pan between series
- `[x]` **Play / Pause Cine** (`Play.pdf` / `Pause.pdf`) — Play/stop cine loop
- `[x]` **Cine Speed & Loop** (`Speed`) — Loop checkbox + 1–60 im/s slider
- `[ ]` **Thick Slab / MIP Panel** (`MIP.tif`) — Mean / MIP / MinIP slab thickness
- `[ ]` **DICOM Meta-Data (XML)** (`XML.icns`) — Inspect all DICOM tags of active slice

### Optional / Customizable 2D Viewer Toolbar Items in Horos
- `[ ]` **Filters / Convolution** (`Filters`) — Sharpen, smooth, custom convolution kernels
- `[ ]` **2D Blending** (`2DBlending`) — Subtract / multiply / RGB blending
- `[ ]` **Series Switcher** (`Series`) — Next / Previous series buttons (thumbnail click works)
- `[ ]` **Subtraction** (`Subtraction`) — DSA mask subtraction, pixel shift (N/S/E/W), contrast/brightness
- `[ ]` **Send to PACS** (`Send.icns`) — C-STORE active series
- `[ ]` **RGB Factors** (`RGB`) — R/G/B channel weights & BW/RGB conversion
- `[ ]` **Export DICOM / JPEG / TIFF / Raw** (`Export.icns`)
- `[ ]` **Mail** (`Mail.icns`) / **Photos** (`iPhoto2`)
- `[ ]` **Study Status** (`status`) — Unread / Reviewed / Dictated / Validated
- `[x]` **Reset Image View** (`Reset.pdf`) — Reset zoom, pan, rotation, WL/WW
- `[ ]` **Revert Series** (`Revert.tif`) — Reload unmodified pixel data
- `[ ]` **Flip Data / Flip Series** (`FlipData.tif`) — Reverse slice order
- `[ ]` **Key Images** (`keyImages`) — Mark/unmark/navigate key images & DICOM SC
- `[ ]` **Tile Windows** (`windows.tif`)
- `[ ]` **SUV Conversion** (`SUV.tif`) — PET Standardized Uptake Value calculation
- `[ ]` **ROI Manager** (`ROIManager.pdf`) — List, rename, group, lock, hide, delete, export ROIs + stats & histogram
- `[ ]` **Report** (`Report.icns`)
- `[ ]` **Flip Horizontal / Flip Vertical** (`FlipHorizontal.pdf`, `FlipVertical.pdf`)
- `[ ]` **Shutter** (`Shutter`) — Circular/rectangular/polygonal display shutter
- `[ ]` **Print / DICOM Print** (`Print.tiff`)
- `[ ]` **12-bit LUT** (`LUT12Bit`) — High-bit-depth grayscale display LUT
- `[ ]` **Navigator Panel** (`Navigator`) — Mini overview map when zoomed in
- `[ ]` **3D Position Panel** (`3DPosition`) — Real-time X/Y/Z mm coordinates
- `[ ]` **Cobb Angle** (`CobbAngle`) — Dedicated orthopedic Cobb angle tool

---

## 4. Major Horos Subsystems (Beyond 2D Toolbar)

- `[ ]` **2D Orthogonal MPR & 3D MPR** (`MPR.xib`, `OrthogonalMPR.xib`) — VTK reslice with linked crosshairs & oblique rotation
- `[ ]` **Thick Slab (MIP / MinIP / Mean)** (`ThickSlab.xib`)
- `[ ]` **Curved Planar Reformation (CPR)** (`CPR.xib`) — Vessel/spine straightened & stretched views
- `[ ]` **3D Volume Rendering / MIP / Surface Rendering** (`VR.xib`) — Transfer function editor, presets, cropping, scissor cut
- `[ ]` **3D Endoscopy / Fly-Through** (`Endoscopy.xib`, `FlyThru.xib`)
- `[ ]` **ROI Volume & 2D/3D Grow-Region Segmentation** (`ROIVolume.xib`, `ITKSegmentation.xib`)
- `[ ]` **PET/CT Fusion & SUV Analysis** (`PETCT.xib`)
- `[ ]` **Calcium Scoring** (`CalciumScoring.xib`)
- `[ ]` **DICOM Structured Reports (SR)** (`SR.xib`)
- `[ ]` **Always-On DICOM Storage SCP Listener + Node Manager + Auto Q/R + Logs** (`LogWindow.xib`, `Query.xib`, `Send.xib`)
- `[ ]` **Anonymization Templates & Custom Tag Rules** (`AnonymizationPanel.xib`)
- `[ ]` **Preferences Window** (`PreferencesWindow.xib`) — Listener, Locations, Database, Viewer, HotKeys, CLUT, WL/WW, 3D, Web
- `[ ]` **Plugin Architecture & Manager** (`PluginManager.xib`)
- `[ ]` **Built-in Web Server / Portal**

---

## 5. Recommended Next Implementation Order (Exact Horos Parity)

1. **Performance & Responsiveness (in progress)** — Lazy slice loading, single-file middle-slice thumbnail cache, in-memory LRU raw-slice cache for instant WL/WW & scrolling, full SQLite metadata persistence.
2. **Complete 2D Viewer Essential Toolbar** — WL/WW presets dropdown (CT Lung/Bone/Brain/Abdomen/Soft Tissue), Flip H/V, Invert, DICOM Meta-Data inspector dialog, Annotations toggle, Image Tiling (1×1, 1×2, 2×2), Series Sync, Cross-reference lines.
3. **Complete ROI Engine** — 2D Point (HU probe), Open Polygon, Perpendicular Axis, Dynamic/Cobb Angle, ROI Selector (move/resize/delete), HU Statistics (Mean/SD/Min/Max/Area), ROI Manager, SQLite ROI persistence.
4. **Database & PACS Completion** — Working Time Interval & Modality filter bars, Smart Albums filtering, Delete Study/Series, Anonymizer dialog, DICOM C-STORE Send, Persistent PACS Nodes & Storage SCP listener, DICOM Export & Movie Export.
5. **VTK 2D MPR & 3D Volume Rendering** — Orthogonal MPR + Thick Slab (MIP/MinIP/Mean) → 3D VR / MIP / Surface → CPR & Segmentation.
