# nemo-smpl — Features & Release Notes

**Current Version:** v1.4.2  
**Release Date:** March 11, 2026

---

## Feature Tracking

This document tracks which features in nemo-smpl are upstream and which are exclusive.

### Upstream (Merged into linuxmint/nemo)

None yet — we're working on contributing suitable features upstream.

### Pending Upstream

These features are candidates for upstream contribution:

- [ ] **Page Cache Throttle** — PR [#3726](https://github.com/linuxmint/nemo/pull/3726)
- [ ] **Configurable Keybindings** — PR [#3722](https://github.com/linuxmint/nemo/pull/3722)
- [ ] **Substring Search** — PR [#3718](https://github.com/linuxmint/nemo/pull/3718)

---

## nemo-smpl Exclusive Features

These features are developed for nemo-smpl and are not expected to be accepted upstream.

### F3 Quick Preview

Double Commander-style instant file viewer:

- Text, image (including animated GIFs and camera RAW: DNG, ARW, CR2, NEF…), audio/video (GStreamer), and hex dump modes
- Native paged Markdown, EPUB, plain UTF-8 FB2, basic DRM-free MOBI, PDF and CBZ previews, shared with the right preview pane; document paging, Ctrl+wheel zoom and F3 search
- Fenced Mermaid flowcharts, sequence diagrams and charts render offline through the pinned Mermaid CLI and local headless Chromium, with the result embedded in the native document
- Reflowable book previews follow the active theme's paper/text colors; PDFs and comics retain their original appearance, and embedded images are not inverted
- Reading positions are remembered per document (page and scroll offset) and restored on the next preview; invalidated when the file changes, toggled under Preferences → Preview
- Directory analysis: F3 on a folder shows Pareto bar chart + ranked biggest-files list
- Paged text/hex viewer using `pread()` + LRU cache — handles multi-GB files with ~512 KB resident
- **Timecode display**: live `hh:mm:ss:ff` timestamp (monospace) with auto-detected framerate
- **Frame stepping**: `<` (comma) steps back one frame, `>` (period) steps forward — pauses playback automatically, like YouTube
- **Keyboard controls**: PgUp/PgDn scroll the current document; configurable Ctrl+Left/Right switch files. In media, Space = play/pause, M = mute/unmute, and Left/Right seek. F toggles fullscreen outside text entry.
- **Image controls**: Fit fills the preview without distorting the image; wheel zoom anchors at the pointer, and left-button dragging pans zoomed images without allocating a full zoomed bitmap
- **RAW previews**: camera RAW files are decoded with LibRaw rather than accepting an embedded TIFF thumbnail
- **Filename footer**: the current filename stays visible at the bottom, including fullscreen
- **File information (I)**: toggle file and available camera metadata, with an OpenStreetMap location map when GPS coordinates exist (uncached tiles require network access)
- **Media information**: original image/video dimensions and aspect ratio; audio/video duration, codecs, stream bit rates, average overall bit rate, frame rate, sample rate and channels when available. Shared with the preview pane; GPS remains available for geotagged JPEG and supported RAW photos.
- Escape to dismiss; documents/images reuse the preview window, while each F3 media activation opens a taskbar-visible player. Closing a file-manager window stops its own players, without affecting other windows' players or active file transfers
- **Media playlist**: Ctrl+L toggles current-directory audio/video tracks; previous/next buttons and Ctrl+Left/Right, audible autoplay, automatic next track, and Delete-to-Trash using the existing confirmation/error workflow
- **Audiobook speeds**: 0.5x through 3x, including 2x and 3x, with pitch preservation; each player retains its rate across tracks and seeks
- **Player volume**: independent 0–100% slider beside mute, including fullscreen; volume/mute are restored across player windows and process restarts without changing existing players
- **Loudness normalization**: optional cached -16 LUFS gain before user volume, with a -1 dBTP ceiling and no compression. Uncached tracks play immediately at their original level while a single low-priority worker analyzes them for subsequent plays
- **Playlist following**: Ctrl+L reveals the playing row; Ctrl+Left/Right updates the playlist cursor, selection, and scroll position
- **Music visualization**: persistent named dropdown with fixed effects or explicit Automatic rotation; twelve original projectM presets, six licensed modern shader presets, stereo FFT bars, scrolling stereo spectrograms and reactive digital rain on opaque black. Bounded background rendering, reduced-animation support and flashing-effects warning. Optional quiet 200/240 Hz binaural tones remain off by default, without medical claims
- **Procedural flight**: Stellar Voyage's stars and planets and Earthflight's mountains, sandy shores, forests, and lakes are generated native 3D scenes, not videos. Hidden, minimized, and fully covered visualizations suspend rendering and PCM analysis without stopping audio; visible unfocused players keep moving
- **Player display**: fullscreen with hover transport; Escape exits fullscreen first. Native-alpha backgrounds and letterboxing preserve opaque foregrounds, without whole-window opacity
- Split view moved to Ctrl+F3
- File-pane and right-preview dividers use a theme-aware 1-pixel line with a wider invisible resize target
- Modular architecture: `NemoImageViewer`, `NemoPreviewDetails`, `NemoPagedViewer`, `NemoDocumentViewer`, `NemoPreviewUtils` shared between sidebar pane and quick preview
- Document converters run offline in a restricted Bubblewrap process. Mermaid uses a memory-, swap- and task-limited systemd scope; the viewer does not execute document scripts. No DRM or unsandboxed conversion fallback; unsupported variants, missing dependencies and limits are reported explicitly.

### Shared Directory Analyzer Widget

- Reusable `NemoDirAnalyzer` widget for directory-size Pareto analysis
- Used by both the Overview page (per-volume) and F3 Quick Preview (per-folder)
- Vertical bar chart + ranked list with clickable paths
- Background async scan with `"scan-finished"` signal

### Verify After Copy/Move

- Copy verification defaults to on and is a persistent preference, shared by the copy dialog, clipboard, drag-and-drop, and API operations. The copy dialog offers "Verify copied and existing files". Copied moves always verify; a native rename is not a checksum-verified copy.
- Verified streamed copies compute SHA-256 while reading the source, then flush and read back the unpublished destination to compare it. Copied moves additionally check the captured source before deleting it; verification and safe source retirement can require extra reads.
- Verified copies also compare existing regular files against the source with SHA-256. Stable matching files count as already present only after the required synchronization, without rewriting them or adding undo actions for them. Both source and destination must remain unchanged during comparison.
- Different existing contents are a conflict, not evidence of corruption: **Replace**, **Replace All**, rename, or skip. Replacement requires explicit approval and recovery storage for the displaced destination. Atomic exchange is preferred; qualified local filesystems without it use the retained-backup path below without extra prompts. **Replace All** still checks each existing file and does not rewrite verified matches. Unreadable or changing files are not treated as mismatches.
- If an existing regular source or target has no usable etag/modification-time token, a verified copy cannot establish stable comparison or replacement approval: both files are retained and the operation is reported unverifiable/incomplete, not corrupt. This also applies to known size differences; verification is never silently downgraded.
- Moves keep size, identity, and content/change checks around the transfer and source retirement. Copied moves capture the original in a controlled namespace before the final comparison and deletion; successful moves reclaim source space. Detected changes stop deletion and retain or safely restore the original.
- Mismatch, incomplete readback, or unavailable verification before publication never replaces an existing destination or deletes the source
- Copies and verification reads must cover known file sizes; premature end-of-stream is not accepted as a completed or verified transfer
- Staging and checked synchronization apply to ordinary same-filesystem copies too. The legacy `safe-cross-fs-copy` preference no longer disables these safeguards.
- Cross-filesystem copy-and-delete moves always verify regular files before deleting their source. Supported same-filesystem moves retain a native rename path with checked synchronization and recovery records, without checksum reads of the moved payload. Moving a directory can require inspecting and synchronizing its tree, but not copying every file's contents. Synchronizing pending writes can still take time; replacing an existing file still verifies the displaced destination retained for recovery.
- Local stream copies keep the writer open through checked `fsync`, then publish using an atomic no-replace operation or guarded exchange and flush the affected directories. There is no stat-then-rename or destructive GIO-overwrite fallback.
- Errors after a namespace change are reported as incomplete with the actual destination/recovery state. An item may already have moved; Nemo does not blindly retry or roll back over a newer file.
- Destination roots and relevant local source parents are pinned and revalidated so a disappeared or replaced mount cannot silently redirect a queued move into its underlying directory.
- Directory-symlink traversal is refused in hardened transfers, including symlinks in root/ancestor paths. Use the actual directory location instead of a symlink alias.
- Unsupported destination filesystems/backends are refused before transfer mutation, including remote destinations, unqualified network/FUSE mounts, and volatile tmpfs destinations. Remote sources can be copied to supported local storage; remote-source moves are refused rather than deleting an original on unproven backend guarantees.
- On qualified local filesystems without atomic exchange (including exFAT), **Replace** first durably retains the old destination with a no-replace rename, then publishes the prepared new entry with another no-replace rename. This is not an atomic swap: interruption can leave the destination name absent, with old and new data retained in recovery/source locations. A racing new destination is never overwritten. No-replace rename, owned recovery storage, and checked synchronization remain mandatory; other I/O errors do not enable a weaker overwrite.
- Destructive Restore/Move operations from the virtual Trash backend are also refused when a safe paired payload/metadata operation cannot be established. Use a verified Copy from Trash to supported local storage instead; the original remains in Trash until you explicitly remove it.
- `posix_fadvise(DONTNEED)` requests cache eviction, but is not a physical-media read guarantee. Checked synchronization relies on the operating system, filesystem, and device honestly honoring their contracts.
- Cancel/Skip/Skip All retain unsafe items rather than disabling later verification
- Short staging/recovery names accommodate long final filenames; symbolic links are copied and compared without following their targets. A custom name for a copied directory applies only to its root, not to every child.
- Stream-copy staging files start private. Source permissions and timestamps are copied where supported; when a backend supplies no Unix permissions (or default target permissions are requested), a local stream-copy staging file conservatively keeps mode `0600`
- Pull-only remote sources can still copy to local storage through GIO's native backend. Its output stays in a private temporary folder and uses checked filesystem-wide `syncfs` with an error-tracking descriptor opened before the transfer; requested verification still requires a readable source. Separate backend processes receive Nemo-PID-qualified descriptor paths, not `/proc/self` paths. If a backend cannot access that protected namespace, the copy fails without switching to an unpinned public pathname.
- Copies and moves automatically merge existing destination folders without a folder-level skip/merge prompt. Every source child is processed and extra destination files are never deleted. Conflicting files still require a decision; merging a folder does not authorize overwriting its files. File-to-folder or folder-to-file replacement requires a different destination name rather than deleting existing data before the replacement is ready.
- Symbolic-link equality means matching link text, without following the target (including broken links or links to FIFOs). Existing-file recognition applies to copies only, not skipped moves or intentionally named duplicates.

#### Recovery and limits

- Recovery storage uses `.nemo-recovery-<UID>/<HH>/transaction-<UUID>` at the reported locations. The two-character bucket limits directory growth for large libraries. Use **Show Hidden Files** (`Ctrl+H`) to see it. Owner markers identify the controlled containers; do not edit those markers. `record-<phase>` files describe the transaction, with URI bytes base64-encoded so unusual filenames remain unambiguous. Depending on the operation, `payload` contains staged new data or an exchange-displaced destination, `previous-destination` the retained-backup replacement's old destination, `captured-source` a retained original, or `undone` data kept for guarded redo. Replacement records identify the method and slots; prepared records describe intent, not proof that the following rename completed.
- Replaced destinations and redo/recovery payloads do not expire when undo history changes or Nemo exits. They consume disk space; remove them only after confirming they are no longer needed. Successful copied moves reclaim the source file's data. Completed owned metadata-only transactions are cleaned up; guarded undo allocates a fresh transaction when needed. Data-bearing or unknown entries are never garbage-collected, and there is no automatic recovery replay.
- Guarded file/symlink copy undo and supported same-filesystem move undo identify the entries created by the operation and refuse conflicts with newer data. They do not blindly overwrite a newer file or recursively delete unrelated folder contents.
- Native-move undo/redo checks inode identity and metadata, including the filesystem's change timestamp, instead of rereading the moved file for checksums.
- Undo records containing newly created folders/trees, cross-filesystem moves, or insufficient safety information are refused before mutation. A merge into existing directories can still be undone when its records contain only supported file operations; unrelated existing children remain untouched. A refusal detected before any undo mutation keeps history available and is not reported as user cancellation or a successful restore. Use the reported recovery data or a separate verified copy when manual restoration is needed.
- Results retain recovery locations and incomplete-operation reasons. A failure after publication or source retirement is not a promise that the original pathname still exists; consult the reported state before retrying.
- A recovery-initialization attempt that touches storage and then fails stops further initialization attempts for that namespace in the same job. Later retained files can repeat the originating error without having attempted another write. Resolve the storage problem and start a new operation. Failed or uncertain initialization directories are retained at the reported locations rather than swept automatically.
- Keep source and destination files unchanged during a transfer. Identity and checksum checks detect changes, but are not filesystem snapshots and cannot freeze an already-open concurrent writer after the final check.
- File-content verification does not certify preservation of all ownership, ACLs, extended attributes, timestamps, or hard-link relationships. Unsupported optional metadata is distinguished from fatal I/O and space errors.
- These safeguards apply to hardened `smpl_features=true` builds, not the upstream-comparison build with that option disabled. They are not a whole-job transaction or a guarantee against hardware failure. Keep independent backups.

### Copy/Move Completion Feedback

- The non-modal File Operations panel keeps reported results until **Close**. Closing it clears completed summaries and hides the panel; active transfers continue.
- **Dock / Undock** moves the same transfer controls between a separate window and a resizable panel at the bottom of Nemo. The choice is remembered across operations and restarts. Docked progress stays with its Nemo window instead of floating over other workspaces.
- Closing the dock's host window leaves active transfers in the background. Reportable results still produce notifications; opening another Nemo window restores the panel without interrupting the jobs.
- **Preferences → Behavior → Show completion results for successful copies and moves** controls successful summaries and notifications (on by default). **Don't show successful transfers again** in the completion UI changes the same setting. Failures, partial/skipped work, cancellations, unknown outcomes and unverified retained files are never suppressed, and transfer verification is unchanged.
- Each new copy/move batch opens the selected panel immediately, including queued or paused transfers. A previous hidden result does not leave later batches invisible. Already-finished successes do not open a panel when successful results are disabled.
- Native-move progress names the current file and shows item counts. Open source and destination panes refresh after each completed native item, including F6 and drag-and-drop batches; remaining files do not have to finish first.
- Missing-source diagnostics in **Details** include escaped source/destination URIs, the pinned source folder, and folder-handle versus pathname lookup results. Starting Nemo with `G_MESSAGES_DEBUG=Nemo` also logs native-move phases and elapsed times in release builds. Finish existing transfers and exit existing Nemo processes first so the new process receives the setting. These diagnostics contain filenames and paths.
- Active work does not display 100% merely because all bytes have been submitted. Flushing and verification remain unfinished work; indeterminate progress clears stale percentages, including the status icon.
- Copy/move results distinguish success, incomplete/skipped work, failure and cancellation. SHA-256 file-content verification and symbolic-link target checks are reported separately. Atomic renames and empty folders are not described as checksum-verified.
- Newly copied files, verified existing files, and existing files retained without verification have separate counters. With verification off, ordinary retained-file conflicts can finish neutrally as **existing files retained (not verified)**; this is not content-confirmed success. Known differences, unexamined skipped folders, failures, and cancellation remain incomplete. Successful copy callbacks require every source item to be actually copied or verified already present.
- Fully successful copies clear the original source selection only if that view, location and selection stayed unchanged. F5/Copy To, same-process clipboard paste and internal drag-and-drop use explicit weak source tracking; changed selections, navigation, closed tabs, failures, unverified retention and external/unknown origins are left alone. Destination highlighting is preserved without overriding newer user selections.
- If you hide the panel during an active batch, reportable completions send a desktop notification without reopening it. The status icon or notification opens the results; a fresh copy/move batch also opens the panel again.
- Nemo retains the latest 50 reported text summaries in memory, with an explicit notice when older results are omitted. Results are not written to disk. A visible floating summary keeps Nemo running until closed; hidden results do not. Docked results live with their host window. If Nemo exits, the desktop notification is the remaining record, subject to the desktop's notification-retention settings. Reopening a result after exit requires a desktop notification backend that supports restarting application actions; freedesktop notification backends can only reopen it while Nemo is running.
- Transfer completion is separate from safe device removal. All removal entry points share per-operation feedback, and only successful completion of the removal request reports removal success.
- Device removal waits for users to finish or cancel queued, running, and paused operations; new transfers are refused while removal is in progress. This gate is deliberately conservative across devices.
- Removal does not offer forced unmount or automatically empty the device's trash. Use the explicit Empty Trash action separately, and never unplug based only on a transfer percentage.

### Per-Pane Location Labels

- Compact path label above each pane in dual-pane mode
- Tilde-shortened paths (e.g. `~/Documents`) or URIs for non-local locations
- Configurable via GSettings key `show-dual-pane-location-labels` (default: on)
- Preference checkbox under Views → Behavior

### Embedded Icon Defaults

- Flat XSI symbolic artwork and Adwaita file/place icons are built into Nemo, including dynamic device names and Nemo's own sidebar/layout/progress icons
- Missing or incomplete themes need no installed icon package or generated symlink cache; usable themed icons retain precedence
- Device selection checks actual lookup results rather than trusting an icon-cache name alone
- Artwork sources, hashes, and license/attribution notices are maintained in `gresources/default-icons/` and installed with Nemo

### MTP Empty Folders

- Successful empty phone folders remain ordinary empty folders, without an unlock warning or repeated two-second reloads
- Access guidance is driven by explicit load errors, not file counts or generic permission/libmtp messages
- Successful loads and navigation end pending access retries; both MTP URIs and their local GVfs aliases are recognized without synchronous device queries

### Preview Pane (Alt+F3)

- Live image/video preview with EXIF metadata display (works on both X11 and Wayland)
- GPS map display for geotagged photos (OpenStreetMap)
- Adjustable preview width (Ctrl+[ / Ctrl+])
- **Media keyboard shortcuts**: Ctrl+M = mute/unmute, Ctrl+Space = play/pause
- Toggle metadata details panel with Shift+Alt+F3
- All preview pane shortcuts are configurable via `org.nemo.keybindings`

### Disk Usage Overview

- Full-page **Dashboard / Heatmap** toggle preserves the donut/Pareto dashboard
  and adds a native, file-type-colored treemap for a selected mounted volume.
  Tile areas represent file sizes; small items are grouped visually without
  dropping their bytes. Folder zoom, path/size tooltips, keyboard navigation,
  and opening a file's containing folder are read-only.
- The full hierarchy is collected only when Heatmap is selected, on a dedicated
  low-priority worker. Leaving the heatmap cancels unfinished work; completed
  snapshots are retained until **Measure Again** or an Overview refresh.
- Interactive Pareto charts for each mounted volume
- Deep directory scan with top offenders list
- Side-by-side layout (chart + list) with bookmark/anchor navigation
- Background cache with periodic refresh
- Overview scans run to completion in the background rather than stopping at a
  time limit and presenting an unfinished ranking as final. Unreadable contents
  are marked as an incomplete scan, including in cached results.
- Totals measure scanned file sizes, not the sum of overlapping ranked parents
  and children. Scans include hidden contents, do not follow symbolic links, and
  stay on the selected filesystem; other mounted filesystems are scanned
  separately. File-size totals can differ from filesystem space used by metadata,
  snapshots, compression, sparse files, and inaccessible contents.
- F3 folder analysis retains its short scan budget but explicitly labels
  time-limited results as incomplete.

### smplOS Live Theming

- Accent colors, backgrounds, and selection highlights update instantly via `theme-set`
- The loader prefers `$XDG_CONFIG_HOME/smplos/nemo-theme.css` when
  `XDG_CONFIG_HOME` is absolute. Only a missing preferred file falls back to
  `~/.config/smplos/nemo-theme.css`, the path written by smplOS `theme-set`.
  An unset or relative XDG path uses the HOME path. Both candidates are watched
  for debounced live reload, including creation and atomic replacement.
  Malformed, empty, or unreadable preferred CSS logs a warning and preserves
  the last valid theme, rather than falling through. Removing the preferred
  file activates the HOME fallback; removing both restores the GTK theme.
- smplOS themes ship generated `nemo.css` files. Their `app_background_opacity`
  controls only the background, not window, text, or icon opacity.
- RGBA-capable file-manager and F3 preview windows on a composited screen advertise
  `.smplos-native-alpha`. Generated CSS paints the background once on
  `.nemo-window.smplos-native-alpha:not(.nemo-desktop-window)` or
  `.nemo-quick-preview.smplos-native-alpha`; structural descendants stay
  transparent to avoid compounded alpha. GTK maintains native opaque regions
  when the background changes, including returning to opacity `1.0`.
- `.nemo-preview-pane` and `.nemo-query-editor` provide stable theme hooks.
  `.nemo-secondary-label` keeps stock dimming without a smplOS theme; the native
  alpha theme uses opaque muted text instead. Media pixels, selection/control
  highlights, menus, and ordinary dialogs retain their own rendering.
- Desktop windows never opt into this capability. Missing RGBA support,
  noncomposited X11, and older Nemo versions retain opaque generated backgrounds.
  Compositor loss/restoration updates the capability on already-open windows;
  the RGBA visual is selected only before realization, never swapped live.
  Without generated CSS, the ordinary GTK appearance remains in control.
- Compiled under `#ifdef NEMO_SMPL` (`-Dsmpl_features=true`).

The isolated regression suite can be run without changing the desktop:

```bash
meson setup build --prefix=/usr -Dtracker=false
meson test -C build --suite theme --print-errorlogs
```

It uses a private Xvfb display, D-Bus session, home/config directories, and memory
settings. Pixel checks cover single-layer alpha, opaque glyph/icon interiors,
secondary labels, backdrop states, and the real Nemo icon/list/compact/sidebar
and preview widget hierarchy. A synthetic X11 compositor-selection owner tests
real GDK availability events and opaque fallback transitions, not compositor
blending. These Cairo/X11 checks do not replace a native Wayland compositor check
when validating a release.

### Archive Support

- **Browsing**: Enter/double-click ZIP, 7z, TAR/compressed TAR, RAR and ISO images
  to browse their contents read-only through Nemo's native virtual folders
- **ISO paths**: A dedicated ISO reader preserves Rock Ridge names and relocated
  deep directories instead of exposing conflicting internal relocation paths
- **Preview/extract**: F3 and sidebar previews work on archive members; copy
  individual files or folders out with the normal copy commands
- **Navigation**: Up/Backspace from an archive root returns to its containing
  folder with the archive selected
- No whole-archive temporary extraction or writable FUSE mount helpers
- Large listings use a temporary disk-backed metadata index rather than keeping
  every member's full file information in memory; unchanged archives reuse it
- **Creation**: Alt+F5 copies selections into a new maximum-compression 7z archive;
  Alt+Shift+F5 removes originals only after the new archive is complete and verified
- The archive destination defaults to the other pane when open, otherwise the
  current folder. Directory structure is retained, but original security metadata
  (ownership, permissions, ACLs and extended attributes) is not stored
- **Parent navigation**: An always-present `..` entry leads up where a parent
  exists; it stays first and is excluded from file operations and Select All
- Unsupported/encrypted formats and corrupt archives report errors

### MTP Device Support

- Automatic udev rules prevent gphoto2 conflicts
- Retry logic for transient USB "device busy" errors
- Clear error messages: "Phone locked?", "Driver missing?", "Device busy"
- Covers Samsung, Google Pixel, HTC, LG, Sony, Motorola

### Command-Line Flags

- `--class` / `-c`: Set custom WM_CLASS at launch (for compositor floating rules)
- `--select` / `-s`: Open parent directory and highlight a specific file

### Other Enhancements

- **Zen mode (Alt+Z)** — per-window panes and location bars only, with normal layout restoration and no changes to saved visibility preferences. Its shortcut is configurable; the pane context menu also provides an exit. Active transfers continue in the background.
- **Theme-aware file appearance** — optional, default-on filename colors for common file types with background-adjusted contrast, plus outline-style file icons and distinct standard-folder icons. Selection and high-contrast text colors, thumbnails, cover art and custom icons are preserved. Both preferences update live in Views.
- **Expandable Favorites sidebar** — list every saved file and folder beneath Favorites, with live updates, name sorting, keyboard navigation and a remembered expanded/collapsed state.
- **Remember folders by default** — reopen the last closed window's folders, tabs and split-pane state, including its active pane; configurable in Behavior preferences. Search tabs remember their starting folder, and explicit folder launches override restoration.
- **Breadcrumb favorites and bookmarks** — right-click any breadcrumb directory to save that location without navigating there. Ctrl+D bookmarks the current folder; Ctrl+Alt+B adds it to Favorites. Both shortcuts are configurable.
- **Configurable Keyboard Shortcuts** — edit all keybindings via preferences, including media controls (`toggle-mute`, `toggle-play`)
- **Live toolbar shortcut hints** — hover over a toolbar button to see its action and current shortcuts on separate lines; changes in shortcut preferences are reflected immediately.
- **Ctrl+arrow folder navigation** — Ctrl+Left/Right move through visited folders, Ctrl+Up opens the parent, and Ctrl+Down opens the selected folder in the current pane without launching files. All four are configurable; existing Alt navigation and text-entry editing are preserved, and new defaults do not overwrite assigned chords.
- **Substring Search** — match anywhere in filename, not just prefix
- **Type-to-jump ranking** — consecutive, case-insensitive filename matches; prefixes come before infix matches without reordering or filtering the panel. Matching text is bold while the query is active, including Unicode filenames.
- **Type-to-jump navigation** — Up/Left move to the previous match, Down/Right to the next; Ctrl+G and Ctrl+Shift+G remain available. All are configurable in the Type to Jump keyboard-shortcut category and apply only during typing mode.
- Search empty-state messages appear only after an empty search completes and clear when results arrive or a new search starts
- **Search return navigation**: Escape and non-editing Backspace leave search results and return to the starting folder, including cancellation while a search is still loading.
- **Containing folders**: Ctrl+Alt+O opens a selected result's folder and highlights the item; Ctrl+Alt+Shift+O opens it in the other pane without replacing the search. Both actions are available in the context menu and configurable in Keyboard Shortcuts.
- **Tab-based Pane Splitting** — Tab to switch focus, Ctrl+N for new split pane
- **Copy Path** — right-click "Copy Path" to clipboard
- **Cover Art Directory Icons** — directories with `cover.jpg`/`cover.png` use them as folder icons
- **Performance Fixes** — USB copy throttling, memory leak corrections, use-after-free crash fixes

---

## Version History

### v1.4.2 (March 2026)

- **`#ifdef NEMO_SMPL` compile guards**: All parent-folder-entry code wrapped with compile-time guards for clean upstream separation — comment out `#define NEMO_SMPL 1` in `config.h.meson.in` to build without smplOS additions
- **Sidebar cross-section keyboard navigation**: Arrow keys in sidebar now cross section boundaries (e.g. from Bookmarks into Devices) instead of stopping at section edges
- **"..' parent folder entry**: Optional `..` row pinned at top of list view for navigating to parent directory — toggle via View menu or GSettings key `show-parent-folder-entry`
- Upstream sync: confirmed 0 commits behind upstream `linuxmint/nemo` master

### v1.4.1 (March 2026)

- **Media keyboard shortcuts**: Ctrl+M = mute/unmute preview audio, Ctrl+Space = play/pause preview pane, M/Space in F3 dialog
- **Timecode display**: live `hh:mm:ss:ff` timestamp in F3 Quick Preview with auto-detected framerate
- **Frame stepping**: `<` (comma) / `>` (period) step back/forward one frame in F3 preview
- **Sidebar focus on F9**: F9 toggle now selects first sidebar node (Overview) and clears file view selection on show; restores file view focus on hide
- Fixed 4 compiler warnings across 3 files
- Keybinding swap: Ctrl+M = mute (was create symlink), Ctrl+Shift+M = create symlink (was mute)

### v1.4.0 (March 2026)

- **Wayland-compatible video preview**: Replaced X11 overlay (`xvimagesink`) with `appsink` + Cairo rendering in both F3 Quick Preview and sidebar Preview Pane — video now works on X11 and Wayland equally
- **Camera RAW image support**: DNG, ARW, CR2, CR3, NEF, ORF, PEF, RAF, RW2, and 10+ more RAW formats rendered via libraw in both sidebar and F3 preview
- **New dependency**: optional `libraw` (≥0.20) for RAW image decoding; `gstreamer-app-1.0` for appsink
- Removed all X11-specific video code (`videooverlay.h`, `gdkx.h`, `GDK_WINDOW_XID`, `bus_sync_handler`)
- Video rendering uses mutex-protected `cairo_surface_t` frame buffer with aspect-ratio letterboxing
- Cleaned up debug logging from GStreamer pipeline

### v1.3.0 (March 2026)

- Renamed project from smplos-nemo to **nemo-smpl** across all docs, CI, and source
- Consolidated README.md and FEATURES.md — removed duplication, unified branding
- Upstream linuxmint CI no longer runs on release branch (no more stale artifacts)
- Cleaned up old GitHub releases (v1.0.x, preview-demo-assets)
- **F3 Quick Preview**: instant file viewer (text, image, media, hex, directory analysis)
- **Shared NemoDirAnalyzer widget**: directory-size Pareto analysis reused by Overview + F3
- **Verify after copy/move**: SHA-256 checksum checkbox in F5/F6 dialogs
- **Per-pane location labels**: compact path display above each pane in dual-pane mode
- **Cover art directory icons**: cherry-picked from upstream PR #3728
- **Keybinding changes**: F3 → Quick Preview, Ctrl+F3 → Split View
- Modular preview architecture: NemoImageViewer, NemoPagedViewer, NemoPreviewUtils
- Overview page refactored — ~350 lines of duplicated scan code removed
- Debian CI build fixed (LMDE 7 image)

---

## Contributing

### Feature Requests

[Open an issue](https://github.com/KonTy/nemo/issues) on the nemo-smpl repository.

### Development

1. Create a feature branch: `git checkout -b feature/my-feature`
2. Implement and test locally
3. Create a PR against the `release` branch
4. If suitable for upstream, we'll prepare a clean PR to [linuxmint/nemo](https://github.com/linuxmint/nemo)

---

**Maintained by:** smplOS Development Team
