# Darkroom improvement backlog

**Open:**

- **Named label chips on cards:** cards show display-only label dots; removal goes through the context-menu Labels
  checklist. Named chips would be removed by dragging one off the card: a deliberate gesture, so a misclick cannot
  remove a label.
- **Owned/referenced model for videos:** a photo is either owned (stored under `<root>/Photos/<label>`) or referenced at
  its external path; a video's source stays wherever import put it, and only its frame folder is library-owned.
  Extending the split to videos needs decisions on:
  - where owned sources live; label rename, delete and relocation would then move source files, not only frame folders
  - migrating existing libraries with scattered sources
  - whether Copy/Move to a chosen folder (`anySourceDir`) survives
  - Delete and Rename of referenced items: both act on the external file today, for photos too
  - failure UX for a missing referenced source: frame extraction, re-extraction and ghost re-import need it
  - integrity-scan drift kinds: referenced source missing, owned source outside the library
  - name collisions for sources moving into the library; photo import already auto-renames
- **Portable libraries:** label-to-folder matching is case-insensitive (`ordinaryLabelIdByName`, the `renameLabel` path
  rewrite). On a case-sensitive file system it misses a folder whose case differs from its label's display name, as
  after moving a library from Windows.
- **Video decodes without a hardware decoder:** the dispatcher's 2 GPU threads stay idle, and `cpuThreadPool` has
  logical processors - 1 workers. On the Pi, 4 CPU tasks with one decoder thread each previewed in 0.79-0.91x the time
  of today's 3 with automatic slice threads, from one run per setting (video-thumbnail-performance.md, finding 37).
  Confirm with more runs before changing the count.
- **Longest video decodes first:** the 8500T's warm preview passes last about as long as their slowest preview, with
  1.3-2.4 of 6 cores idle. Dispatching the costliest previews first could shorten the pass's tail; it needs a cost
  estimate before the read, and overlaps with assigning "either" bundles by device refusal. Unverified that the slowest
  previews start late.

**Decided against or deferred:**

- **Async full-frame extraction:** extraction behind a modal dialog was judged acceptable for its explicit workflows.
- **Deduplicate zoom persistence/debounce:** three short consumers remain clearer than an abstraction. Revisit if a
  fourth consumer appears or the behavior grows.
