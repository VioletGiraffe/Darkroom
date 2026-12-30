#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
// Several declarations take QDir; QDir also supplies QString and QStringList.
#include <QDir>
RESTORE_COMPILER_WARNINGS

#include <functional>

class QDateTime;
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

// Byte-for-byte comparison with a size short-circuit.
[[nodiscard]] bool filesAreIdentical(const QString& pathA, const QString& pathB);

// An empty path fails; an already-absent path succeeds.
[[nodiscard]] bool deleteFolderRecursivelyIfPresent(const QString& folderPath);

// Renames the file or folder at path within its folder through file-operations' inlineRename: never replaces an existing entry,
// and changes only the letter case on any filesystem.
[[nodiscard]] bool renameInPlace(const QString& path, const QString& newName);

// Name-sorted frame image filenames directly in dir. Suffix matching is case-insensitive.
[[nodiscard]] QStringList listFrameImageFiles(const QDir& dir);
// Whether listFrameImageFiles would list a file of this name.
[[nodiscard]] bool isFrameImageFile(const QString& fileName);

// Full paths accepted by filterPredicate, recursively or among immediate children. Order is filesystem-defined.
[[nodiscard]] QStringList collectFilesInDirectory(const QString& directory, bool recursive,
                                                  const std::function<bool(const QString&)>& filterPredicate);

// Best-effort recording date: the earliest of the two file times and the date and time in a camera or screenshot file name, such as
// IMG_20240315_123045.jpg, "2024-03-15 12-30-45.mkv", DJI_20240315123045_0001_D.mp4.
// Dates before 1997 are ignored. Invalid when no date is left.
[[nodiscard]] QDateTime earliestFileDate(const QString& fileName, const QDateTime& creationTime, const QDateTime& modificationTime);

// A position in a video as text for a file name, "0.01.23.456": Windows file names cannot hold colons
[[nodiscard]] QString positionForFileName(qint64 positionMs);

// The first of "<stem><suffix>", "<stem> (1)<suffix>", "<stem> (2)<suffix>" and so on that names nothing in folder, as a full path
[[nodiscard]] QString firstFreePath(const QString& folder, const QString& stem, const QString& suffix = {});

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
