---
name: verify-dicom-nodes
description: Check that a saved Radiova DICOM node keeps the host, port, and AE title that Query/Retrieve, Send, autorouting auto-send, and Auto Query auto-pull use. Use when changing PacsNodes, Locations node saving, Query/Retrieve node lists, Send destinations, RoutingRules, or Auto Query node selection.
---

# Verify DICOM nodes

A saved DICOM node must keep the same host, port, and called AE title after reload, and Query/Retrieve, Send, autorouting, and Auto Query must build the transfer from those saved fields plus the local calling AE. If that breaks, Radiova queries, pulls, or sends studies to the wrong peer, or a node the user just added disappears from those lists.

No C++ model checker is installed here. This check runs the real `PacsNodes` code on generated node lists. It does not open a DICOM association.

## When a change needs this check

Run it after any edit to:

- `radiova/src/net/PacsNodes.cpp`
- `radiova/src/net/PacsNodes.h`
- `radiova/src/ui/PreferencesDialog.cpp` (`applyNodesFromTable`, `nodeFromRow`)
- `radiova/src/ui/QueryRetrieveDialog.cpp` (`refreshNodeList`, `saveCurrentNode`, `currentNode`, `retrieveSelectedStudy`)
- `radiova/src/ui/MainWindow.cpp` (`sendSelectedToPacs`, `configureAutoQuery`, Auto Query restart)
- `radiova/src/net/RoutingRules.cpp` (`routeFile`)
- `radiova/src/net/AutoQuery.cpp`

## Coverage

Last confirmed against these functions:

- `PacsNodes::replaceNodes`, `save`, `reload`, `addNode`, `node`, `queryNodes`, `sendNodes`, `sendNodeNames`
- `PacsNode::toDicomNode`

Sync commit: `2a130506f2ae651fcd52becbd5469c107bbbf795`

`radiova/` is untracked in this repository. That commit is the surrounding tree. The confirmation is of the working-tree sources listed above. Move the sync commit forward only after you confirm that this check still describes those functions at the new commit.

## Run

From the repository root:

```bash
radiova/verify/dicom-nodes/run.sh
```

The script compiles `radiova/verify/dicom-nodes/check.cpp` with the current `PacsNodes` sources, writes settings under a temporary directory, and runs 4000 generated cases. Pass a smaller count only while debugging: `radiova/verify/dicom-nodes/run.sh 20`.

A pass prints `dicom node check passed`. A failure prints `COUNTEREXAMPLE` and the node fields that changed.

## How to read a failure

The counterexample is a generated Locations save or a Query/Retrieve `addNode` save. Read it as:

1. The user saves a node with a host, port, AE title, Q&R flag, and Send flag.
2. Radiova reloads `PacsNodes`.
3. The reloaded node, the Query/Retrieve list, the Send list, or `toDicomNode` no longer matches that save.

That is a product bug when the sources above still implement the same save and reload. It is a modeling error when a listed function changed on purpose and the checker still expects the old normalization, such as a new rule for blank names or ports. Update `check.cpp` to the new intended behavior, rerun, and only then move the sync commit.

## Bounds and what this does not cover

- Up to 6 generated nodes per case, plus one `addNode` save.
- Names, hosts, and AE titles up to 8 or 10 characters from letters, digits, dots, and spaces.
- Ports from -2 through 70000.
- Q&R, Send, activated, and retrieve mode are generated.

Not covered: C-ECHO, C-FIND, C-MOVE, C-GET, WADO, TLS, the listener inbox, modality matching in `RoutingRules::matches`, and whether a remote PACS accepts the association. Those need a live DICOM peer. This check only covers the node record those operations read.
