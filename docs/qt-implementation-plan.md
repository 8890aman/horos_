# Radiova Qt implementation plan

## Product target

Radiova is a cross-platform diagnostic imaging workstation for Windows, Linux, and macOS. The interaction model follows Horos: dense database browser, fast 2D viewer, multimonitor windows, reconstruction workspaces, and keyboard/mouse-driven diagnostic navigation.

## Architecture

```text
radiova/
├── CMakeLists.txt              # Qt 6/C++ build
├── resources/                  # Radiova logo, icons, styles
└── src/
    ├── main.cpp                # application entry, theme, metadata
    ├── core/
    │   ├── DicomScanner        # recursive DICOM discovery/metadata indexing
    │   ├── DicomImageReader    # GDCM pixel decoding and QImage conversion
    │   └── StudyRecord         # patient/study/series index model
    └── ui/
        ├── MainWindow          # database browser, sources/albums, menus
        ├── ViewerWindow        # Horos-like 2D viewer shell
        ├── ImageViewport       # image canvas, WL/WW, zoom, slice navigation
        └── QueryRetrieveDialog # Q/R workflow shell
```

## Library choices

- Qt 6 Widgets — primary cross-platform UI
- GDCM — initial DICOM parsing/pixel decoding
- DCMTK — future DICOM networking, query/retrieve, store SCP/SCU, TLS
- VTK — future MPR, volume rendering, surface rendering, endoscopy
- ITK — future segmentation/registration
- SQLite — future persistent database index

## Milestone sequence

### Milestone 1 — runnable workstation shell

- Radiova-branded Qt application
- Horos-like menus and toolbar structure
- Database browser layout with sources, albums, study table, thumbnail strip
- Recursive DICOM import/scan
- Basic metadata index in memory
- Double-click study/series to open 2D viewer
- Dark diagnostic viewport
- Scroll through slices where multi-frame/multiple-instance data exists
- WL/WW mouse adjustment
- Zoom/pan baseline behavior
- Query/Retrieve dialog shell

### Milestone 2 — local database and 2D diagnostic workflow

- SQLite persistent database
- Series grouping by StudyInstanceUID/SeriesInstanceUID
- Real thumbnail generation
- Measurements/annotations/ROI model
- Multi-view tiling and synchronization
- Key images and workspace state
- Export JPEG/TIFF/DICOM/movie baseline

### Milestone 3 — DICOM networking

- Store SCP listener
- Store SCU send
- C-FIND query
- C-MOVE/C-GET retrieve
- DICOM node configuration
- TLS support
- Auto-routing

### Milestone 4 — MPR/3D/advanced imaging

- VTK integration
- Orthogonal MPR
- Thick slab MIP/MinIP/mean
- Volume rendering
- Surface rendering/export
- CPR
- Endoscopy/fly-through
- PET/CT fusion/SUV
- Segmentation/registration

### Milestone 5 — clinical hardening

- Validation matrix
- Measurement accuracy tests
- DICOM conformance statement
- Audit logging/security hardening
- Installer/signing/notarization
- Performance benchmarking
- Regulatory documentation workflow

## Licensing boundary

Horos is LGPLv3 with AGPL-linked dependencies. Radiova must preserve copyright/license notices when reusing or deriving Horos code. The initial Qt implementation is a clean architecture implementation informed by Horos behavior and feature evidence, not a copy of its AppKit UI code.
