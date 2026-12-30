# Product

<!-- impeccable:product-schema 1 -->

## Platform

adaptive

## Users

Radiologists, imaging technologists, researchers, and clinical staff reviewing DICOM studies on desktop workstations. The primary job is fast diagnostic-style review: find a study, inspect series, adjust windowing, measure anatomy, move through slices, and use PACS workflows. Confirmed by the user's clinical diagnostic use-case statement; detailed user roles remain an open decision.

## Product Purpose

Radiova is a cross-platform desktop medical imaging workstation for Windows, Linux, and macOS. It recreates the Horos/OsiriX workflow and operating model while using Radiova branding. Success means a Horos user can immediately recognize the database browser and 2D viewer workflow without retraining.

## Positioning

Radiova's distinct mechanism is a Horos-like workstation experience implemented on a cross-platform Qt/C++ foundation rather than macOS-only AppKit. It is a rebrand/port-inspired product, not a novel viewer workflow.

## Operating Context

Dense desktop radiology workstations, diagnostic review rooms and research environments, local DICOM media/folders, PACS query/retrieve, multi-window review, mouse-driven window/level adjustment, slice scrolling, measurements, and eventual MPR/3D workflows.

## Capabilities and Constraints

Confirmed target platforms: Windows, Linux, macOS. Confirmed implementation direction: Qt 6/C++ with DICOM imaging libraries. Confirmed branding asset: Radiova logo in `branding/`. Confirmed intended use includes clinical diagnostic use, which creates validation and regulatory obligations. The current application is a prototype and is not clinically validated.

## Brand Commitments

Use the Radiova name and supplied logo. The user explicitly wants the interface structure and feel to match Horos closely rather than a new modern visual language. Radiova branding should appear in identity locations without changing the Horos operating model.

## Evidence on Hand

- Horos source artifacts and XIB interface definitions in this repository.
- Horos feature-parity checklist: `docs/horos-feature-parity-checklist.md`.
- Radiova UI direction notes: `docs/radiova-ui-direction.md`.
- Supplied Radiova logo: `branding/radiova-logo.jpg` and icon resources.
- Synthetic CT DICOM test data generated at `/tmp/radiova-test-dicom/ct` for development verification.

## Product Principles

1. Preserve Horos workflow familiarity before visual novelty.
2. Dense, scanable workstation UI is a feature, not a defect.
3. The image viewport is dominant; chrome must recede.
4. Cross-platform behavior should remain consistent while respecting desktop conventions.
5. Clinical-use claims require validation, traceability, and cautious labeling.
