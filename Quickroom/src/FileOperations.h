#pragma once

#include "Windows/PathDeletion.h"
#include "fileoperations/fileoperationtypes.h"

#include <functional>

class ImageViewerWindow;
class PhotoCompareWindow;
class QMimeData;
class QWidget;
class VideoPlayerWindow;

namespace FileOperations
{
	// Puts paths on the clipboard as file URLs. cut adds the markers file managers read as "move on paste".
	// Leaves the clipboard unchanged when paths is empty.
	void putPathsOnClipboard(const QStringList& paths, bool cut);
	// Puts paths on the clipboard as text, one per line, with native separators. Leaves the clipboard unchanged when paths is empty.
	void putPathsOnClipboardAsText(const QStringList& paths);

	// The local files of mime's URLs; other URLs are dropped.
	[[nodiscard]] QStringList localFilePaths(const QMimeData& mime);
	// Whether mime carries a cut marker from this app or a file manager.
	[[nodiscard]] bool isMarkedAsCut(const QMimeData& mime);
	// Whether mime holds virtual files: contents without a path, which only the shell can paste. Always false outside Windows.
	[[nodiscard]] bool holdsVirtualFiles(const QMimeData& mime);

#ifdef _WIN32
	// Pastes the clipboard into destinationFolder with Explorer's own Paste command, on a thread of its own.
	// Before a move, open players and viewers release the files moved. Cut files are taken off the clipboard once all are moved.
	void startShellPaste(const QString& destinationFolder);
#endif
	// Returns once every shell paste has finished, dispatching events meanwhile. Called after the event loop ends.
	void waitForShellPastes();

	// Copies or moves sources into destinationFolder in a progress dialog that blocks parent's window while in the foreground.
	// Before a move, open players and viewers release the files moved.
	void startTransfer(TransferKind kind, const QStringList& sources, const QString& destinationFolder, QWidget* parent);
	// Whether moving source into destinationFolder is predicted to be a rename; false when that cannot be determined.
	// Reads both paths' filesystem metadata.
	[[nodiscard]] bool isOnSameVolume(const QString& source, const QString& destinationFolder);

	// Asks first when deleting permanently or when paths include a folder; files go to Trash unasked.
	// Returns the paths that are gone afterwards.
	[[nodiscard]] QSet<QString> deleteWithConfirmation(const QStringList& paths, PathDeletion::Mode mode, QWidget* dialogParent);

	// Asks for a new name and renames path in place; replacing a file asks first, a folder is never replaced.
	// Open players and viewers follow the file. Returns the new path, empty when nothing was renamed.
	[[nodiscard]] QString renameInteractive(const QString& path, QWidget* dialogParent);
	// Asks for a folder name, or a relative path whose missing folders are all created, and creates it in parentFolder.
	// Returns the path of the top-level folder named, empty when nothing was created.
	[[nodiscard]] QString createFolderInteractive(const QString& parentFolder, QWidget* dialogParent);

	// Menu wording for deleteWithConfirmation in the given mode.
	[[nodiscard]] QString deleteActionText(PathDeletion::Mode mode);

	// Give the window its removal actions: Del is Trash, Shift+Del is permanent. onDeleted receives each deleted path.
	void installDeleteActions(ImageViewerWindow& viewer, std::function<void(const QString& path)> onDeleted = {});
	void installDeleteActions(VideoPlayerWindow& player, std::function<void(const QString& path)> onDeleted = {});
	// The same for the comparison's pane menu, with Trash only.
	void installDeleteAction(PhotoCompareWindow& compareWindow, std::function<void(const QString& path)> onDeleted = {});
}
