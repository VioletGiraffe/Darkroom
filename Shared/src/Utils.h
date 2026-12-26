#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
// Several declarations take QDir; QDir also supplies QString and QStringList.
#include <QDir>
#include <QHash>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <optional>
#include <vector>

class QDateTime;
class QDropEvent;
class QMimeData;
class QWidget;

// Clears a stale QSS :hover after a popup's mouse grab bypasses normal leave dispatch. A synthetic Leave is
// insufficient because :hover follows WA_UnderMouse; a real hover is preserved when the cursor has not moved.
void clearStuckHoverIfCursorLeft(QWidget* w);

// Returns min(maxFrames, files.size()) distinct full paths, sampled evenly over the middle 10%-90% of the sorted input,
// or over all of it when the window is smaller than that.
[[nodiscard]] QStringList pickEvenlySpacedFrames(const QDir& dir, const QStringList& files, int maxFrames);

[[nodiscard]] bool isDirectoryOrSupportedFile(const QString& path);

[[nodiscard]] bool hasSupportedPaths(const QMimeData* mime);
[[nodiscard]] QStringList supportedPaths(const QMimeData* mime);
// The local paths in mime, each folder replaced by its images: recursively, natural-sorted per folder. Files are not filtered.
[[nodiscard]] QStringList droppedFilesWithFolderImages(const QMimeData* mime);
// Accepts event as a copy, or ignores it when the source offers no copy.
// Never a move: a source such as Explorer deletes the originals after a drop that reports a move.
void acceptDropAsCopy(QDropEvent* event);

// Byte-for-byte comparison with a size short-circuit.
[[nodiscard]] bool filesAreIdentical(const QString& pathA, const QString& pathB);

// An empty path fails; an already-absent path succeeds.
[[nodiscard]] bool deleteFolderRecursivelyIfPresent(const QString& folderPath);

// Renames the file or folder at path within its folder through file-operations' inlineRename: never replaces an existing entry,
// and changes only the letter case on any filesystem.
[[nodiscard]] bool renameInPlace(const QString& path, const QString& newName);

// Lexical, case/separator-insensitive path key. Does not resolve symlinks or junctions.
[[nodiscard]] QString pathComparisonKey(const QString& path);

// Whether path is one of roots or lies under one, by pathComparisonKey. Empty paths and roots never match.
[[nodiscard]] bool isPathAtOrUnder(const QString& path, const QStringList& roots);

// path below root, '/'-separated and spelled as in path, by pathComparisonKey. Empty for root itself; nullopt when path is not at or under root.
[[nodiscard]] std::optional<QString> pathRelativeTo(const QString& path, const QString& root);

// A completed move of a file or folder.
struct PathMove
{
	QString from;
	QString to;
};
// Finds where paths went. A lookup takes the same time however many moves there are.
class PathMoveLookup
{
public:
	explicit PathMoveLookup(std::vector<PathMove> moves);

	// path rebased by the first move from it or from a folder above it; path itself when no move applies.
	[[nodiscard]] QString pathAfterMoves(const QString& path) const;

private:
	std::vector<PathMove> _moves;
	QHash<QString, size_t> _firstMoveByKey; // pathComparisonKey of a move's origin -> index in _moves
};

// Name-sorted frame image filenames directly in dir. Suffix matching is case-insensitive.
[[nodiscard]] QStringList listFrameImageFiles(const QDir& dir);
// Whether listFrameImageFiles would list a file of this name.
[[nodiscard]] bool isFrameImageFile(const QString& fileName);

// Full paths accepted by filterPredicate, recursively or among immediate children. Order is filesystem-defined.
[[nodiscard]] QStringList collectFilesInDirectory(const QString& directory, bool recursive,
                                                  const std::function<bool(const QString&)>& filterPredicate);

// Parses the first yyyyMMddHHmmss of a trailing digit run; extra sub-second digits are ignored. The caller
// removes any extension. Returns an invalid QDateTime when the suffix is absent or invalid.
[[nodiscard]] QDateTime parseTrailingTimestamp(const QString& text);

// Best-effort recording date: filename timestamp, then source creation time, then frame-folder creation time.
[[nodiscard]] QDateTime getSourceFileDate(const QString& sourcePath, const QString& folderPath);

constexpr const char* IssueTrackerUrl = "https://github.com/VioletGiraffe/Darkroom/issues";

void reportMissingFile(QWidget* parent, const QString& path);

// Opens the file in its default app; a missing file or a failed handoff is reported to the user.
void openInSystemApp(QWidget* parent, const QString& path);

namespace ImageDecoding { enum class RawRendering; }

// The shared Settings::RawRendering: how camera raws open in the viewer and in photo compare
[[nodiscard]] ImageDecoding::RawRendering rawRenderingSetting();
void saveRawRenderingSetting(ImageDecoding::RawRendering rawRendering);

// The shared Settings::ColorManagement: whether images are converted to sRGB for display
[[nodiscard]] bool colorManagementSetting();
