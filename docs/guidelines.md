# Darkroom — Coding conventions

Darkroom-specific coding rules. General cross-project principles are not repeated here.

## Assertions — use `assert/advanced_assert.h`, never `<cassert>`

Include `"assert/advanced_assert.h"` (from cpputils, already on INCLUDEPATH). `<cassert>` aborts the process
in debug and is compiled out in release; the `assert_*_r` macros log the failure and keep running, so
invariant violations are caught in shipped builds without crashing.

- `assert_r(expr)` — log on failure, do not abort.
- `assert_message_r(expr, msg)` — same, with a custom message.
- `assert_unconditional_r(msg)` — always-fail, for unreachable paths.
- `assert_and_return_r(expr, retval)` — assert + early return on failure (also `assert_and_return_message_r`,
  `assert_and_return_unconditional_r`). These double as early-return guards.
- `assert_debug_only(expr)` — debug-only; use only where the check is too expensive for release.

Default to `assert_r`. Reach for `assert_debug_only` only for expensive checks.

## Containers — prefer `std::vector` over `QList`

Default to `std::vector` for any container. In Qt 6 `QList` is contiguous, so the real differences are its
copy-on-write (hidden detach costs on every non-const access — hence the `std::as_const` ranged-for idiom)
and its hard requirement that elements be copy-constructible (move-only types like `std::unique_ptr` holders
don't compile). `std::vector` has neither problem. Mirrors the stdint-over-Qt-typedefs preference: standard
C++ by default, Qt types at Qt seams.

Reach for `QList` only with a specific reason: the data crosses a Qt API boundary that speaks
`QList`/`QStringList` (a conversion would be pure noise), the immediately surrounding code already handles the
same data as `QList`, or CoW cheap-copy is genuinely wanted. (`QHash`/`QSet` are out of scope — the rule is
about `QList`.)

**Corollary:** on a Qt container, prefer the STL-compatible method name over the Qt-flavored duplicate —
`empty()` over `isEmpty()`, `push_back()`/`emplace_back()` over `append()`, `size()` over `count()`,
`front()`/`back()` over `first()`/`last()`. Keeps code uniform with adjacent std containers and makes a later
container-type swap a smaller diff.

## Identity — carry `MediaItemId`, not a path, across boundaries

When referring to a *tracked* media item across a call or time boundary, carry its `MediaItemId`
(`Core/MediaItemId.h`) rather than a filesystem path: paths change on rename, relocation and label moves, the id
never does. The catalog API (`folderForMediaItem`, `addLabel`, …) is id-based — match it.

Where only a path is at hand, such as a viewer or player reporting its current file, resolve it with
`Catalog::mediaItemAtSourcePath` at the moment it is needed. Never treat a file's name or size as its identity.

Paths are still correct where you genuinely need the file on disk (open, copy, relocate, import).

## Dialogs — flush caller-visible state from `done(int)`, not the destructor

When a dialog accumulates state that its caller must observe immediately after `exec()` returns, flush it from
an overridden `done(int)` before delegating to `QDialog::done`, not from the destructor. `done()` covers acceptance,
rejection, Escape, and window close while the dialog still exists. Reserve destruction for state no caller waits on,
such as a persisted splitter position.

## File drops — accept as a copy

A window that only reads dropped files accepts the drag and the drop with `acceptDropAsCopy()` (`Utils.h`), in
`dragMoveEvent` as well as `dragEnterEvent`, never with `acceptProposedAction()`. Shift makes Move the proposed action,
and a source such as Explorer deletes the originals after a drop that reports a move. A window that moves the files
itself reports `Qt::TargetMoveAction`, as Quickroom's browser does.

## Sorting — natural sort for strings that may contain numbers

Most user-visible strings (file and media names) contain numbers, so sort them with natural comparison, not
plain lexicographic `<` / `QString::compare`:

```cpp
#include "utils/naturalsorting/cnaturalsorterqcollator.h"
// NaturalSort::lessCaseSensitive / NaturalSort::lessCaseInsensitive
// NaturalSort::MapKeyLess: the comparator of a map or a set
```

(from the qtutils submodule).

## i18n — route user-facing strings through `tr()`

All user-facing strings in the apps' sources are wrapped for translation-readiness (no `.ts` file / `QTranslator`
wired up yet). Match this for new UI strings:

- Member-function strings use `tr(...)`; free-function / namespace-scope strings use `QObject::tr(...)`.
- A sentence is one `tr()` string, with `%1` placeholders for the variable parts:
  `tr("Failed to create label:\n%1").arg(path)`. Never split a sentence into translated pieces: word order differs
  between languages.
- Separately translated items may be joined with a pure separator when each one is a complete phrase on its own, such
  as the entries of a list or a set of counts.
- Don't add `Q_OBJECT` solely for `tr()` — strings-only.
- Leave un-wrapped: `QSettings` keys, stylesheet/QSS, object names, ffmpeg args/paths, `QTime` format codes,
  JSON keys, pure separators (`", "`, `" - "`, `"<br>"`), and iconic single glyphs (★, ⏳, ↑, ↓, ×).

## Qt images

Read [qtutils' image-quirks page](../qtutils/docs/qt-image-quirks.md) before querying a `QImage`'s layout: some
queries that look like metadata scan the pixels.

## `QString::arg` fill characters — `QChar('0')`, not `u'0'` (until the Qt floor reaches 6.9)

A `char16_t` fill character makes a numeric `arg(n, width, base, fill)` call ambiguous on Qt 6.8: it also matches the
`double` overload. Qt 6.9+ accepts it, so CI (Qt 6.12) does not catch it. Remove this rule when the floor stated in
[DARKROOM.md](DARKROOM.md) reaches 6.9.

## Image scaling — `ImageProcessing::resizeWithQtFallback`

Scale a `QImage` with `ImageProcessing::resizeWithQtFallback()` (image-processing, `resize/qimage_resize.h`): the
project's resizer, with `QImage::scaled` where the resizer refuses the images. Don't pair `ImageProcessing::resize`
with a fallback of your own.

## Tests — Catch2 test names select their test

No `,`, `[`, `]` or backslash in a test name: they are Catch2's test-spec syntax. `runCatchSession()`
(cpp-template-utils) runs nothing while a test's name does not select that test on the command line.

## Qt styling / QSS

Read [qtutils' styling-quirks page](../qtutils/docs/qt-styling-quirks.md) before any `QComboBox` or general
QSS customization. It records known framework limits and the established remedies in the qtutils theme module.
