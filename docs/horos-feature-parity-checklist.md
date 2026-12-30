# Radiova / Horos feature-parity checklist

> Current implementation status and prioritized missing-feature analysis: [radiova-horos-gap-analysis.md](radiova-horos-gap-analysis.md).

Generated: 2026-12-15

Target product: **Radiova** — a Windows, Linux, and macOS diagnostic imaging workstation with a Horos-like workflow and Radiova branding.

Reverse-engineering method: evidence-first static inspection of the upstream Horos repository using the REA workflow. Primary evidence sources are:

- `Horos/Resources/en.lproj/MainMenu.xib` — complete application menu structure
- `Horos/Resources/en.lproj/Viewer.xib` — 2D viewer controls and export options
- `Horos/Resources/en.lproj/Query.xib` — DICOM query/retrieve interface
- `Horos/Resources/en.lproj/MPR.xib`, `CPR.xib`, `VR.xib`, `SR.xib`, `Endoscopy.xib`, `PETCT.xib` — reconstruction and 3D interfaces
- `Horos/Resources/en.lproj/ROI*.xib`, `ROIVolume.xib`, `ITKSegmentation.xib`, `CalciumScoring.xib` — measurement and analysis interfaces
- `Preference Panes/*/Base.lproj/*.xib` — configuration surface
- `Horos/Info.plist`, `.gitmodules`, and `Horos/Sources` class inventory — file associations, dependencies, and implementation evidence

Limitations: this checklist is derived from static artifact evidence. It does not prove every feature works in the current upstream build. Runtime verification still needs a macOS test system and, eventually, clinical validation.

---

## Radiova brand direction

Logo: `branding/radiova-logo.jpg`

Extracted visual tokens:

- Primary navy: `#022346`
- Deep navy variant: `#011C3C`
- Accent orange: `#FA700B`
- Neutral blue-gray: `#96A4B0`
- Background white: `#FCFCFC`

UI direction: keep the dense Horos diagnostic-workstation workflow, but replace all product identity with Radiova. Use navy for application chrome/primary navigation, orange for active tools and important accents, dark neutral viewing surfaces for diagnostic image windows, and restrained clinical spacing/typography.

---

## 1. Application shell and platform

### Application basics

- [ ] About dialog
- [ ] Preferences system
- [ ] Check for application updates
- [ ] Check installed plugin updates
- [ ] Quit/hide/show application window management
- [ ] Reset preferences
- [ ] Save/load preferences
- [ ] Synchronize preferences from a URL
- [ ] Administrator authentication option for changing preferences
- [ ] Application notifications
- [ ] Localization/language enablement
- [ ] Configurable hotkeys
- [ ] Recent studies menu
- [ ] Window tiling, minimization, resizing, fullscreen, and multi-window arrangement

### Cross-platform Radiova shell requirements

- [ ] Windows installer and portable build
- [ ] Linux package/AppImage/deb/rpm build
- [ ] macOS signed/notarized app bundle
- [ ] Consistent Radiova icon, splash screen, application menu, and document icons
- [ ] Qt-based replacement for macOS-only AppKit/XIB behavior

Evidence: `MainMenu.xib`, `OSIGeneralPreferencePanePref.xib`, `OSIHotKeysPref.xib`, `OSIViewerPreferencePanePref.xib`

---

## 2. Local database and study management

### Database windows and organization

- [ ] Main database window
- [ ] Albums and sources drawer
- [ ] History/comparative studies drawer
- [ ] Create a new database folder
- [ ] Open an existing database folder
- [ ] Multiple database sources/locations
- [ ] Local database paths
- [ ] Remote/shared Horos/OsiriX-style databases
- [ ] Database search
- [ ] Search window with DICOM-aware filtering
- [ ] Recent studies list
- [ ] Sort series and images using configurable rules

### Albums

- [ ] Add album
- [ ] Add smart album
- [ ] Delete selected album
- [ ] Save/export albums
- [ ] Import albums
- [ ] Create default albums
- [ ] Smart album filtering by study metadata, date, modality, and SQL-like predicates

### Study/series management

- [ ] Merge selected studies
- [ ] Delete selected exams/studies/series
- [ ] Copy linked files into database folder
- [ ] Edit DICOM metadata when DICOM editing is enabled
- [ ] Store/load comments and status fields in DICOM fields
- [ ] Study statuses such as empty, unread, reviewed, dictated, validated
- [ ] Comments fields at study/series level
- [ ] Rebuild entire database
- [ ] Rebuild SQL index file
- [ ] Rebuild selected thumbnails
- [ ] Database auto-cleaning by age, last-opened date, disk space, comments, albums, or linked-file rules
- [ ] Validate files before importing from external media
- [ ] Optionally copy imported files into database storage or link originals
- [ ] Use DICOMDIR structure when exporting to filesystem
- [ ] Series parsing rules: split multi-echo MR, split/combine cardiac CT, ultrasound series-per-file behavior, localizer/scout grouping

Evidence: `MainMenu.xib`, `OSIDatabasePreferencePanePref.xib`, `SmartAlbum.xib`, `BrowserController*`, `DicomDatabase*`

---

## 3. Import and supported input data

### Import paths

- [ ] Import files/folders
- [ ] Import image from URL
- [ ] Import raw pixel data
- [ ] Drag-and-drop import
- [ ] CD/DVD insert detection
- [ ] Copy disc contents into database
- [ ] Browse disc as separate source
- [ ] Read DICOMDIR fast path
- [ ] Scan media for DICOM files when DICOMDIR is absent/invalid
- [ ] Validate incoming files before import

### File/object types

- [ ] DICOM files (`.dcm` and extensionless DICOM)
- [ ] ZIP/`osirixzip` study archives
- [ ] DICOMDIR media
- [ ] Horos/OsiriX ROI files (`.roi`, `.rois_series`)
- [ ] Curved MPR path files (`.curvedPath`)
- [ ] Horos/OsiriX database files
- [ ] Horos/OsiriX plugin packages
- [ ] JPEG/TIFF/PNG-style non-DICOM images where supported
- [ ] Analyze/NIfTI-style medical image volumes
- [ ] Bio-Rad PIC files
- [ ] Zeiss/confocal LSM files
- [ ] PDF content where supported
- [ ] DICOM Secondary Capture objects
- [ ] DICOM Structured Report objects
- [ ] DICOM RTSTRUCT/ROI objects
- [ ] DICOM waveforms where supported

Evidence: `MainMenu.xib`, `Horos/Info.plist`, `OSICDPreferencePanePref.xib`, `OSIDatabasePreferencePanePref.xib`, `PluginFileFormatDecoder`, `NIfTI_Library`, `Analyze`, `BioradHeader`, `DCMWaveform`

---

## 4. Export, print, burn, and sharing

### File export

- [ ] Export current image or series to DICOM files
- [ ] Export selected studies/series to DICOM network node
- [ ] Export to JPEG
- [ ] Export to TIFF
- [ ] Export to raw data
- [ ] Export to movie/video
- [ ] Export to email
- [ ] Export to system photo library where platform supports it
- [ ] Export displayed database list
- [ ] Export screen capture in 8-bit RGB
- [ ] Export full 16-bit grayscale data where supported
- [ ] Export current image only, key images/ROIs only, complete series, or 4D series
- [ ] Export all tiled viewers, not only selected viewport
- [ ] Automatically crop exported view to image area
- [ ] HTML export templates for patients/studies/series

### Report export

- [ ] Open report
- [ ] Delete report
- [ ] Convert report to PDF
- [ ] Convert report to DICOM PDF
- [ ] Report templates in RTF/DOC/ODT/Pages-style formats
- [ ] Key-image reporting
- [ ] Report plugin support

### Print and media

- [ ] Standard system print
- [ ] Page setup
- [ ] DICOM print
- [ ] DICOM printer configuration: host, port, AE title, default printer
- [ ] Film layout formats such as 1x1, 1x2, 2x2, 2x3, 3x4, 4x5, 5x7
- [ ] Film size, orientation, destination, trim, magnification, priority, medium, copies
- [ ] Burn studies to CD/DVD
- [ ] Configure supplementary files included on burned media
- [ ] Prefer standard JPEG or compressed transfer syntaxes for burned DICOM media

### 3D surface export

- [ ] Export surface as VRML `.vrml`
- [ ] Export surface as Wavefront `.obj`
- [ ] Export surface as STL `.stl`

Evidence: `MainMenu.xib`, `Viewer.xib`, `MPR.xib`, `VR.xib`, `SR.xib`, `AYDicomPrintPref.xib`, `OSICDPreferencePanePref.xib`, `Reports`, `KeyObjectReport`

---

## 5. DICOM networking and PACS

### Query/retrieve

- [ ] DICOM query/retrieve window
- [ ] Query selected patient from Q&R window
- [ ] Manual query by patient name, ID, birthdate, accession number, modality, date/time, description, referring/performing physician, institution, comments/status, and custom DICOM fields
- [ ] Date presets: today, yesterday, last days/week/month, custom ranges, recent minutes/hours
- [ ] Modality filtering
- [ ] Multiple DICOM nodes/sources with retrieval priority ordering
- [ ] Retrieve selected studies/series/images
- [ ] Auto query/retrieve instances
- [ ] Auto query/retrieve refresh intervals
- [ ] Retrieve previous/comparative studies automatically
- [ ] PACS On-Demand matching and retrieval
- [ ] PACS On-Demand integration with database search, smart albums, and web server functions

### DICOM node configuration

- [ ] Add/edit/delete DICOM nodes
- [ ] AE title, address, port configuration
- [ ] Query/retrieve, send, WADO, C-MOVE, C-GET, TLS capabilities per node
- [ ] Verify node connectivity
- [ ] Character-set selection for DICOM text encoding
- [ ] Transfer syntax selection per destination
- [ ] Bonjour network node discovery
- [ ] Import/export/sync DICOM node lists

### Listener/server behavior

- [ ] DICOM listener/store SCP while application is running
- [ ] Configurable AE title and port
- [ ] Preferred transfer syntaxes
- [ ] Incoming file handling: unchanged, decompress, compress, replace existing files
- [ ] DICOM TLS listener and certificate configuration
- [ ] C-GET SCP support
- [ ] C-FIND SCP support
- [ ] Store/verify service-class user behavior
- [ ] Abort incoming DICOM Store-SCU processes
- [ ] Network logs and retention rules
- [ ] Connection timeouts and server mode

### Routing and sharing

- [ ] Automatic DICOM routing rules
- [ ] Route filtering with database/SQL-like predicates
- [ ] Route scheduling and delayed delivery
- [ ] Include previous studies in routes
- [ ] Retry behavior and destination verification using C-FIND
- [ ] Auto-delete files after successful transfer
- [ ] Horos/OsiriX-style database sharing over network
- [ ] Password protection for shared database
- [ ] XML-RPC remote control server
- [ ] Custom `horos://` / `osirix://`-style URL support
- [ ] WADO client/download support

Evidence: `Query.xib`, `OSILocationsPreferencePanePref.xib`, `OSIListenerPreferencePanePref.xib`, `OSIAutoroutingPreferencePanePref.xib`, `OSIPACSOnDemand.xib`, `DCMTK*`, `WADODownload`, `WADOXML`, `XMLRPCMethods`

---

## 6. DICOM compression, encoding, and transfer syntaxes

- [ ] Implicit Little Endian
- [ ] Explicit Little Endian
- [ ] JPEG Baseline
- [ ] JPEG Extended
- [ ] JPEG Lossless
- [ ] JPEG-LS Lossless
- [ ] JPEG-LS Lossy quality levels
- [ ] JPEG 2000 Lossless
- [ ] JPEG 2000 Lossy quality levels
- [ ] RLE compression
- [ ] Per-modality compression rules
- [ ] Compression quality rules based on matrix size
- [ ] Compress selected DICOM files
- [ ] Decompress selected DICOM files
- [ ] Compress/decompress incoming listener files automatically
- [ ] Validate DICOM objects after conversion

Evidence: `MainMenu.xib`, `OSIGeneralPreferencePanePref.xib`, `OSIListenerPreferencePanePref.xib`, `OSILocationsPreferencePanePref.xib`, `CharLS`, `OpenJPEG`, `Grok`, `GDCM`, `DCMTK`

---

## 7. Supported modalities

Horos interfaces expose filters or behavior for these modalities:

- [ ] CR — Computed Radiography
- [ ] CT — Computed Tomography
- [ ] MG — Mammography
- [ ] XA — X-Ray Angiography
- [ ] RF — Radiofluoroscopy
- [ ] NM — Nuclear Medicine
- [ ] DX — Digital Radiography
- [ ] DR — Digital Radiography variants
- [ ] ES — Endoscopy
- [ ] PT — Positron Emission Tomography
- [ ] SR — Structured Reporting
- [ ] SC — Secondary Capture
- [ ] MR — Magnetic Resonance
- [ ] AU — Audio
- [ ] OT — Other
- [ ] RG — Radiographic imaging
- [ ] XC — External-camera photography
- [ ] VL — Visible light
- [ ] US — Ultrasound

Evidence: `Query.xib`, `OSIPACSOnDemand.xib`, `OSIViewerPreferencePanePref.xib`

---

## 8. 2D diagnostic viewer

### Viewer navigation

- [ ] Open one or more 2D viewer windows
- [ ] Next/previous series
- [ ] Next/previous patient
- [ ] Series list panel
- [ ] Thumbnail list panel
- [ ] Scroll through slices
- [ ] Cine/play controls with adjustable frame rate
- [ ] Loop scrolling through series
- [ ] Navigator panel
- [ ] 3D position panel
- [ ] Magnifying lens/loupe
- [ ] Fullscreen mode
- [ ] Multi-monitor viewer placement and management

### Layouts and workspaces

- [ ] Image tiling layouts up to 4x4
- [ ] Window tiling rows/columns up to 9x9
- [ ] Automatically tile windows when opening/closing series
- [ ] Group series of same study on same screen
- [ ] Reserve database screen for database window
- [ ] Magnetic window resizing/movement
- [ ] Save workspace state
- [ ] Load workspace state
- [ ] Reset workspace state
- [ ] Save/load workspace state as DICOM SR
- [ ] Automatic workspace save/load
- [ ] Hanging protocols based on modality, study description, prior studies, tiling, synchronization, propagation, and WL/WW

### Basic image manipulation

- [ ] Window width/window level adjustment
- [ ] WL/WW presets
- [ ] VOI LUT support
- [ ] Color lookup tables (CLUT)
- [ ] CLUT editor and CLUT bar
- [ ] Opacity/transfer-function controls
- [ ] Grayscale/RGB conversion in both directions
- [ ] Channel extraction/reinsertion: red, green, blue
- [ ] Reset image view
- [ ] Revert series
- [ ] No rescale/actual size/scale-to-fit modes
- [ ] Zoom, pan, rotate
- [ ] High-quality zoom/interpolation options
- [ ] Flip horizontal/vertical
- [ ] Rotate 0/90/180 degrees
- [ ] Flip complete series
- [ ] Calibrate spatial resolution
- [ ] Propagate settings within/between series
- [ ] Control propagation of WL/WW and zoom behavior
- [ ] Synchronize series by slice position or slice ID, absolute/relative, same-study or cross-study
- [ ] Display cross-reference lines
- [ ] Display DICOM overlays
- [ ] Sort images by instance number or slice location, ascending/descending

### Annotation display

- [ ] No annotations
- [ ] Graphics-only annotations
- [ ] Basic annotations without patient name
- [ ] Full annotations with patient name
- [ ] Plugin-only annotations
- [ ] Custom image annotations built from DICOM fields, database fields, and special values
- [ ] Configurable annotation layouts per modality/orientation
- [ ] DICOM metadata display window

Evidence: `MainMenu.xib`, `Viewer.xib`, `OSIViewerPreferencePanePref.xib`, `OSIHangingPreferencePanePref.xib`, `OSICustomImageAnnotations.xib`, `DCMView`, `ViewerController`, `WindowLayoutManager`, `HangingProtocolController`

---

## 9. Measurements, ROI tools, and segmentation

### Measurement and drawing tools

- [ ] Length measurement
- [ ] Angle measurement
- [ ] Dynamic angle
- [ ] Cobb angle display
- [ ] Rectangle ROI
- [ ] Oval/circle ROI
- [ ] Text annotation
- [ ] Arrow annotation
- [ ] Open polygon ROI
- [ ] Closed polygon ROI
- [ ] Pencil/freehand ROI
- [ ] Point ROI
- [ ] Brush ROI
- [ ] Axis tool
- [ ] Perpendicular-lines tool
- [ ] Repulsor tool
- [ ] Selector tool
- [ ] 3D point/measurement in reconstruction windows

### ROI management

- [ ] Import ROIs
- [ ] Save selected ROIs
- [ ] Save all ROIs in series
- [ ] Delete all ROIs in series
- [ ] Delete ROIs by shared name
- [ ] Select/deselect all ROIs in series
- [ ] ROI manager
- [ ] ROI information window
- [ ] Rename ROI
- [ ] Default ROI name/color/settings
- [ ] Display ROI information only when selected or on hover
- [ ] Display ROI name only
- [ ] Adjustable ROI thickness and font size
- [ ] Flip ROI horizontally/vertically
- [ ] Histogram of selected ROI
- [ ] Create image layer from selected ROI
- [ ] Propagate selected ROI through series or thick slab
- [ ] Propagate into 3D/4D series
- [ ] Copy ROIs as duplicates or aliases
- [ ] Group/ungroup ROIs
- [ ] Lock/unlock ROIs
- [ ] Make ROIs selectable/unselectable
- [ ] Set pixel values inside/outside ROIs
- [ ] Convert RTSTRUCT ROIs to brush ROIs
- [ ] ROI statistics including volume and optional skewness/kurtosis

### ROI volume operations

- [ ] Compute ROI volume
- [ ] Generate missing ROIs between slices
- [ ] Delete generated ROIs
- [ ] Erase ROI content
- [ ] Restore ROI content
- [ ] Render ROI volume with opacity/wireframe/color/textured modes
- [ ] Reconstruct ROI surface using Iso Contour, Delaunay, or Power Crust methods
- [ ] Save ROI volume as DICOM

### Segmentation

- [ ] 2D growing-region segmentation on current image
- [ ] 3D growing-region segmentation across series
- [ ] Threshold/interval-based segmentation
- [ ] ITK segmentation workflow
- [ ] Brush ROI segmentation output
- [ ] Polygon ROI segmentation output
- [ ] Generate new series from segmentation result
- [ ] Set inside/outside pixel values
- [ ] 2D/3D preview
- [ ] Merge segmentation with existing brush ROIs
- [ ] Propagate segmentation in 4D
- [ ] Brush ROI erosion
- [ ] Brush ROI dilatation
- [ ] Brush ROI closing
- [ ] Brush ROI opening
- [ ] Convert between polygon and brush ROIs
- [ ] Merge selected brush ROIs
- [ ] MSRG segmentation implementation evidence

Evidence: `MainMenu.xib`, `Viewer.xib`, `ROI.xib`, `ROIManager.xib`, `ROIVolume.xib`, `ITKSegmentation.xib`, `OSIViewerPreferencePanePref.xib`, `ROI*`, `OSIROI*`, `ITKSegmentation3D*`, `MSRGSegmentation*`

---

## 10. Image enhancement, fusion, and dynamic analysis

### Filters and subtraction

- [ ] Convolution filters
- [ ] Custom convolution matrix size and normalization
- [ ] Apply convolution filter on raw data
- [ ] Subtraction/mask workflow
- [ ] Create new subtraction mask
- [ ] Sharpen subtraction result
- [ ] Pixel shift in eight directions or no shift
- [ ] Subtraction contrast up/down/default
- [ ] Subtraction brightness up/down/default
- [ ] Subtraction sum less/none/more
- [ ] Image fusion modes: subtraction, multiplication, registration, copy ROIs, resample, reorient
- [ ] Plugin-based image filters

### PET/SPECT/NM fusion and SUV

- [ ] Fuse/de-fuse PET/SPECT with CT
- [ ] Flatten fused image
- [ ] PET/NM-specific CLUT behavior
- [ ] Adjustable fusion percentage/type
- [ ] Linear, high-low-high, low-high-low, log, inverse-log, and flat fusion modes
- [ ] Convert PET images to/from SUV
- [ ] Automatic SUV conversion when loading PET where possible
- [ ] SUV acquisition-time source configuration
- [ ] PET-specific WL/WW behavior in percentages or SUV units

### Key images and dynamic series

- [ ] Mark image as key image
- [ ] Mark all images as key images
- [ ] Unmark all key images
- [ ] Mark all images containing ROIs as key images
- [ ] Save as DICOM Secondary Capture and mark as key image
- [ ] Find next/previous key image
- [ ] 4D/cine series navigation and export
- [ ] Export fusion progression as movie
- [ ] Export 4D series dimension as movie/new series

Evidence: `MainMenu.xib`, `Viewer.xib`, `PETCT.xib`, `OSIPETPreferencePanePref.xib`, `LLSubtraction`, `OrthogonalMPRPETCT*`, `KeyObject*`

---

## 11. MPR, thick slab, and oblique reconstruction

- [ ] 2D orthogonal MPR
- [ ] 3D MPR
- [ ] Curved MPR/CPR
- [ ] Orthogonal MPR PET/CT viewer
- [ ] Axial/coronal/sagittal plane navigation
- [ ] Oblique plane reslicing
- [ ] Scout/localizer-based orthogonal reslicing
- [ ] Adjustable reconstruction thickness in millimeters
- [ ] Thick slab modes: MIP, MinIP, mean, volume rendering up/down
- [ ] Slice interval control
- [ ] Rotation/batch reconstruction export
- [ ] Shading controls: ambient, diffuse, specular, specular power
- [ ] Fine/coarse level-of-detail rendering
- [ ] Axis color display controls
- [ ] Synchronized zoom across MPR views
- [ ] MPR DICOM export
- [ ] MPR movie export
- [ ] Export current image, 4th dimension, or generated series
- [ ] Calibration of voxel size, X/Y/Z vectors, and origin before reconstruction

Evidence: `MainMenu.xib`, `MPR.xib`, `OrthogonalMPR.xib`, `PETCT.xib`, `ThickSlab.xib`, `MPR*`, `OrthogonalMPR*`, `OrthogonalReslice`, `LLMPR*`, `LLScout*`

---

## 12. Curved planar reformation / CPR

- [ ] Create curved path through vessel/anatomy
- [ ] Straightened CPR view
- [ ] Stretched CPR view
- [ ] Standard/high-resolution CPR modes
- [ ] Transverse cross-section views
- [ ] Adjustable curved-path thickness
- [ ] Adjustable slab and slice interval
- [ ] Reverse slice order
- [ ] Curved-path simplification
- [ ] Nearest-neighbor and cubic interpolation
- [ ] Creation/editing path modes
- [ ] Path assistant
- [ ] Load curved path from file
- [ ] Save curved path to file
- [ ] Export CPR views to DICOM
- [ ] Include CPR and transverse views in export
- [ ] Export rotating/batch CPR series

Evidence: `MainMenu.xib`, `CPR.xib`, `CPRController`, `CPRCurvedPath`, `CPRGenerator*`, `CPRStraightened*`, `CPRStretched*`

---

## 13. 3D volume, surface, MIP, and stereo visualization

### Core 3D modes

- [ ] 3D MIP
- [ ] 3D volume rendering
- [ ] 3D surface rendering
- [ ] 3D endoscopy
- [ ] CPU raycasting renderer
- [ ] GPU renderer where available
- [ ] Parallel and perspective projection
- [ ] Fine/coarse level-of-detail rendering
- [ ] Raycast supersampling setting
- [ ] Default 3D view size/fullscreen behavior
- [ ] Auto-rotate after inactivity option

### 3D interaction and rendering controls

- [ ] Rotate, zoom, pan/move camera
- [ ] Rotate around focal point or rotate camera
- [ ] Reset initial view
- [ ] Coronal, axial, left/right sagittal views
- [ ] 3D cropping/scissor editing
- [ ] Save/load/delete 3D scissor state
- [ ] Bone removal/sculpt interaction
- [ ] 3D measurement and 3D point tools
- [ ] Point information, radius, color controls
- [ ] WL/WW, CLUT, opacity transfer-function controls
- [ ] 16-bit CLUT editor
- [ ] Shading presets and custom shading coefficients
- [ ] Background/color settings
- [ ] 3D preset save/load/apply
- [ ] Group and label presets
- [ ] DICOM export of 3D reconstructions
- [ ] Animated DICOM series export
- [ ] QuickTime/movie export
- [ ] Rotation movie generation with configurable frame counts
- [ ] Include 4D dimension in export

### Stereo/advanced display

- [ ] Stereo vision support
- [ ] Anaglyph mode
- [ ] Red-blue mode
- [ ] Interlaced mode
- [ ] Left/right dual-screen mode
- [ ] Left/right unique-screen mode
- [ ] Inverted stereo sides
- [ ] Screen geometry, eye distance, and screen-distance calibration
- [ ] 3Dconnexion/SpaceMouse-style input support evidence

Evidence: `MainMenu.xib`, `VR.xib`, `SR.xib`, `OSI3DPreferencePanePref.xib`, `VRController*`, `VRView*`, `SRController*`, `SRView*`, `VTKStereo*`, `3DconnexionClient.framework.zip`

---

## 14. Endoscopy and fly-through

- [ ] 3D endoscopy viewer
- [ ] Fly-through path creation
- [ ] Add FlyThru point
- [ ] Remove FlyThru point
- [ ] Reset FlyThru path
- [ ] Path assistant basic/A-to-B modes
- [ ] Lock path
- [ ] Show path on MPR
- [ ] Camera position on path
- [ ] Focal point on path
- [ ] Look-back mode
- [ ] Scroll-wheel navigation
- [ ] Path step length, resample size, threshold settings
- [ ] Fly-through movie generation
- [ ] Export endoscopy views to DICOM
- [ ] Endoscopy-specific segmentation controls

Evidence: `MainMenu.xib`, `Endoscopy.xib`, `FlyThru.xib`, `Endoscopy*`, `FlyThru*`, `FlyAssistant*`

---

## 15. Clinical/specialized workflows

- [ ] Calcium scoring workflow
- [ ] Calcium scoring thresholds for multislice/electron-beam CT
- [ ] Coronary vessel selection/scoring: LAD and other vessels
- [ ] Calcium volume/mass/score table
- [ ] Calcium score print/save output
- [ ] PET/CT fused review workflow
- [ ] Cardiac 4D CT splitting/combining behavior
- [ ] Multi-echo MR splitting
- [ ] Ultrasound region support
- [ ] DICOM waveform display support evidence
- [ ] Hanging protocols for modality-specific reading workflow
- [ ] Workspace-state persistence as DICOM SR
- [ ] Structured report viewing/editing
- [ ] Key Object Selection-style reporting evidence

Evidence: `CalciumScoring.xib`, `PETCT.xib`, `OSIDatabasePreferencePanePref.xib`, `DCMUSRegion`, `DCMWaveform`, `StructuredReport*`, `KeyObjectReport`, `OSIHangingPreferencePanePref.xib`

---

## 16. Web server, portal, and remote access

### Built-in web server

- [ ] Enable built-in web server
- [ ] Public address/local port configuration
- [ ] HTTPS with certificate
- [ ] WADO server endpoint at `/wado`
- [ ] Restrict WADO to authenticated users
- [ ] Template customization
- [ ] Network/web access logs
- [ ] Flash/QuickTime-style historical movie rendering options
- [ ] Weasis/Horos as web viewer integration
- [ ] Maximum movie frame and image-size limits

### Web users and permissions

- [ ] Require user authentication
- [ ] Admin users can delete studies/series
- [ ] Password reset by email
- [ ] Temporary users with expiration
- [ ] Encrypted ZIP downloads using user password
- [ ] Permission to download DICOM ZIP files
- [ ] Permission to view reports as PDF
- [ ] Permission to share study with another user
- [ ] Permission to upload DICOM files
- [ ] Permission to transfer DICOM files to self/anyone
- [ ] Permission to access all studies of partially accessible patients
- [ ] Permission to navigate albums
- [ ] Study-level filters per user
- [ ] User-specific study lists
- [ ] Admin user-management permission
- [ ] Recently viewed patient list option
- [ ] Email notifications for new studies

Evidence: `OSIWebSharingPreferencePanePref.xib`, `Horos/Resources/WebServicesHTML/*`, `WebPortal*`

---

## 17. Plugins and extensibility

- [ ] Plugin manager
- [ ] Image filter plugins
- [ ] ROI tool plugins
- [ ] Database plugins
- [ ] Report plugins
- [ ] File-format decoder plugins
- [ ] Other plugin categories
- [ ] Horos plugin package support
- [ ] OsiriX plugin compatibility support
- [ ] Plugin update checks
- [ ] Embedded HorosCloud plugin evidence
- [ ] AppleScript scripting commands
- [ ] XML-RPC invocation support
- [ ] URL-based remote control

Evidence: `MainMenu.xib`, `PluginManager.xib`, `PluginManager*`, `PluginFilter*`, `ReportPluginFilter*`, `PluginFileFormatDecoder*`, `Horos.sdef`, `XMLRPCMethods`, `Binaries/EmbeddedPlugins/HorosCloud.horosplugin.zip`

---

## 18. Privacy, security, and anonymization

- [ ] Anonymize studies
- [ ] Anonymization templates
- [ ] Custom DICOM tag anonymization
- [ ] Save/load anonymization templates
- [ ] Preview anonymization tags/values
- [ ] Authentication for preference modification
- [ ] TLS support for DICOM networking
- [ ] HTTPS certificate support for web portal
- [ ] Password protection for shared databases
- [ ] Web-user authentication and permissions
- [ ] Encrypted ZIP downloads
- [ ] Certificate/keychain integration in upstream macOS implementation

Evidence: `Anonymization*.xib`, `DICOMTLS`, `OSIListenerPreferencePanePref.xib`, `OSIWebSharingPreferencePanePref.xib`, `BLAuthentication`, `SFHorosAuthorizationView`

---

## 19. Logging, maintenance, and support utilities

- [ ] Network logs
- [ ] Web access logs
- [ ] General log window
- [ ] Activity/thread monitoring
- [ ] Abort/background process handling
- [ ] Feedback/crash reporting framework
- [ ] OsiriX-to-Horos migration assistant
- [ ] iCloud Drive detection/warning
- [ ] Wait/progress windows
- [ ] Wait rendering windows
- [ ] XML viewer
- [ ] Application splash screen
- [ ] Error/recovery behavior for unreadable incoming files

Evidence: `LogWindow.xib`, `Network Logs` menu, `FeedbackReporter`, `O2HMigrationAssistant.xib`, `ICloudDriveDetector.xib`, `Wait*.xib`, `XMLViewer.xib`, `ThreadsManager`, `LogManager`

---

## 20. Platform-specific integrations in upstream Horos

These exist upstream but need deliberate cross-platform replacements in Radiova:

- [ ] macOS Photos export
- [ ] Apple Mail integration
- [ ] iChat Theater legacy collaboration integration
- [ ] AppleScript automation
- [ ] macOS Keychain/certificate integration
- [ ] Bonjour discovery
- [ ] macOS disc burning integration
- [ ] macOS Finder/file association/drag-and-drop integration
- [ ] macOS fullscreen/multi-screen behavior
- [ ] QuickTime-specific video export behavior
- [ ] macOS Preview integration for exported images/PDFs

Radiova replacement requirement: implement equivalent Windows/Linux/macOS behavior using Qt, platform services, or clearly scoped cross-platform alternatives.

Evidence: `.gitmodules`, `Horos.xcodeproj/project.pbxproj`, `Photos`, `CSMailMailClient`, `IChatTheatre*`, `Scripting_Additions`, `DiscBurningOptions`, `QuicktimeExport`

---

## 21. Radiova clinical-product additions not guaranteed by Horos parity

These are required for a serious clinical diagnostic product even though they are not simply Horos feature-copy items:

- [ ] DICOM conformance statement
- [ ] Formal requirements/specification traceability
- [ ] Verification and validation plan
- [ ] Diagnostic image-quality validation
- [ ] Measurement accuracy validation
- [ ] DICOM interoperability test matrix
- [ ] Cybersecurity threat model
- [ ] Role-based access control across the whole application
- [ ] Tamper-evident audit logging
- [ ] Patient-data encryption at rest
- [ ] Secure update mechanism
- [ ] Offline/online license and deployment model
- [ ] Error recovery and corruption-resistant database handling
- [ ] Human-factors/usability validation
- [ ] Regulatory quality-system documentation appropriate to target markets
- [ ] Clinical safety warnings and intended-use labeling
- [ ] Installer, signing, notarization, and enterprise deployment packages
- [ ] Automated unit/integration/UI/regression tests
- [ ] Performance benchmark suite for large CT/MR/PET datasets

---

## 22. Suggested implementation phases

### Phase 1 — Horos-like core workstation MVP

- [ ] Radiova-branded Qt shell
- [ ] Local DICOM import/index/database
- [ ] Patient/study/series browser
- [ ] 2D viewer with scroll, zoom, pan, WL/WW, rotate/flip
- [ ] Basic measurements and annotations
- [ ] Multi-view tiling and series synchronization
- [ ] DICOM send/receive
- [ ] Query/retrieve
- [ ] Export DICOM/JPEG/TIFF/movie
- [ ] Basic preferences

### Phase 2 — Diagnostic power features

- [ ] Hanging protocols
- [ ] Workspace save/restore
- [ ] Key images
- [ ] Advanced ROI manager
- [ ] ROI propagation/volume/statistics
- [ ] Convolution filters/subtraction
- [ ] Thick slab MIP/MinIP/mean
- [ ] Orthogonal MPR
- [ ] CPR
- [ ] PET/CT fusion and SUV

### Phase 3 — Advanced 3D and specialty workflows

- [ ] Volume rendering
- [ ] Surface rendering
- [ ] Endoscopy/fly-through
- [ ] 3D presets/scissors/shading/stereo
- [ ] Calcium scoring
- [ ] Segmentation
- [ ] Registration
- [ ] Structured reports/report templates
- [ ] Surface export STL/OBJ/VRML

### Phase 4 — Enterprise/network product

- [ ] Auto-routing
- [ ] PACS On-Demand
- [ ] Web portal/WADO server
- [ ] User permissions/sharing/upload/download
- [ ] Plugin system
- [ ] XML-RPC/API automation
- [ ] Advanced logging/monitoring
- [ ] Clinical hardening and regulatory validation
