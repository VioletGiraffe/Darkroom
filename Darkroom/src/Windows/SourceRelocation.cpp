#include "Windows/SourceRelocation.h"
#include "Core/Library.h"
#include "Utils.h"
#include "Windows/LibraryPlayer.h"
#include "Windows/OpenFileRelease.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
RESTORE_COMPILER_WARNINGS

namespace {

using SourceRelocation::Mode;
using SourceRelocation::Outcome;
using SourceRelocation::Relocation;

// Players and viewers stay open without a deleted file, and reopen one that could not be deleted.
[[nodiscard]] bool removeReleasingOpenFile(const QString& path)
{
	const auto reservation = releaseMediaFilesHeldOpen({ path });
	const bool removed = QFile::remove(path);
	if (!removed)
		followMovedMediaFiles({ path }, {});
	return removed;
}

[[nodiscard]] QString copyOrMove(QWidget* dialogParent, const QString& srcPath, const QString& destPath, bool isMove)
{
	const bool ok = isMove ? moveReleasingOpenFiles(srcPath, destPath) : QFile::copy(srcPath, destPath);
	if (!ok)
	{
		QMessageBox::warning(dialogParent, QObject::tr("Error"), QObject::tr("Failed to %1:\n%2\nto:\n%3")
			.arg(isMove ? QObject::tr("move") : QObject::tr("copy"), srcPath, destPath));
		return srcPath;
	}
	return destPath;
}

class FileCollisionDialog final : public QDialog
{
public:
	enum class Result { Overwrite, Skip, SkipAndDelete, Cancel };

	FileCollisionDialog(Library& library, const QString& stagedPath, const QString& destPath, bool isDuplicate, QWidget* parent)
		: QDialog(parent)
	{
		setWindowTitle(isDuplicate ? tr("Duplicate File Found") : tr("File Already Exists"));

		QVBoxLayout* layout = new QVBoxLayout(this);

		QLabel* message = new QLabel(isDuplicate
			? tr("An identical file is already at the destination:\n\n%1\n\nIt won't be imported again. You can optionally delete the redundant staged copy:\n\n%2").arg(destPath, stagedPath)
			: tr("A different file with the same name already exists at the destination:\n\n%1\n\nOverwrite it with the staged file, skip importing this one, or cancel to leave it staged and decide later:\n\n%2").arg(destPath, stagedPath),
			this);
		message->setWordWrap(true);
		layout->addWidget(message);

		QHBoxLayout* buttonRow = new QHBoxLayout;

		if (!isDuplicate)
		{
			// The players are this dialog's children: it would block them otherwise.
			QPushButton* playStaged = new QPushButton(tr("Play Staged File"), this);
			connect(playStaged, &QPushButton::clicked, this, [this, &library, stagedPath] { LibraryPlayer::open(library, stagedPath, this); });
			buttonRow->addWidget(playStaged);

			QPushButton* playExisting = new QPushButton(tr("Play Existing File"), this);
			connect(playExisting, &QPushButton::clicked, this, [this, &library, destPath] { LibraryPlayer::open(library, destPath, this); });
			buttonRow->addWidget(playExisting);
		}

		buttonRow->addStretch(1);

		if (isDuplicate)
		{
			QPushButton* skip = new QPushButton(tr("Skip"), this);
			connect(skip, &QPushButton::clicked, this, [this] { _result = Result::Skip; accept(); });
			buttonRow->addWidget(skip);

			QPushButton* skipDelete = new QPushButton(tr("Skip and Delete Duplicate"), this);
			connect(skipDelete, &QPushButton::clicked, this, [this] { _result = Result::SkipAndDelete; accept(); });
			buttonRow->addWidget(skipDelete);
		}
		else
		{
			QPushButton* overwrite = new QPushButton(tr("Overwrite"), this);
			connect(overwrite, &QPushButton::clicked, this, [this] { _result = Result::Overwrite; accept(); });
			buttonRow->addWidget(overwrite);

			QPushButton* skip = new QPushButton(tr("Skip"), this);
			connect(skip, &QPushButton::clicked, this, [this] { _result = Result::Skip; accept(); });
			buttonRow->addWidget(skip);

			QPushButton* cancel = new QPushButton(tr("Cancel"), this);
			connect(cancel, &QPushButton::clicked, this, [this] { _result = Result::Cancel; accept(); });
			buttonRow->addWidget(cancel);
		}

		layout->addLayout(buttonRow);
	}

	[[nodiscard]] Result result() const { return _result; }

private:
	Result _result = Result::Cancel;
};

// The players opened from the dialog are closed when this returns.
[[nodiscard]] FileCollisionDialog::Result askHowToResolveCollision(Library& library, const QString& stagedPath, const QString& destPath,
	QWidget* dialogParent)
{
	FileCollisionDialog dialog(library, stagedPath, destPath, filesAreIdentical(stagedPath, destPath), dialogParent);
	dialog.exec();
	return dialog.result();
}

// Warns the user when it returns false.
[[nodiscard]] bool ensureDestinationFolderExists(QWidget* dialogParent, const QString& destFolder)
{
	if (destFolder.isEmpty())
	{
		QMessageBox::warning(dialogParent, QObject::tr("Error"), QObject::tr("No destination folder is set for relocating source files - they will be left in their original location."));
		return false;
	}
	if (!QDir{}.mkpath(destFolder))
	{
		QMessageBox::warning(dialogParent, QObject::tr("Error"), QObject::tr("Could not create or access destination folder:\n%1").arg(destFolder));
		return false;
	}
	return true;
}

// I/O failures fall back to the original path so relocation cannot silently drop an import.
[[nodiscard]] Relocation performRelocation(Library& library, QWidget* dialogParent, const QString& path, Mode mode, const QString& destFolder)
{
	const QString destPath = destFolder + "/" + QFileInfo(path).fileName();
	const bool isMove = (mode == Mode::Move);

	// A retry may already point at the destination; do not compare the file with itself.
	if (QFileInfo(path) == QFileInfo(destPath))
		return { Outcome::Import, path };

	if (!QFile::exists(destPath))
		return { Outcome::Import, copyOrMove(dialogParent, path, destPath, isMove) };

	switch (askHowToResolveCollision(library, path, destPath, dialogParent))
	{
	case FileCollisionDialog::Result::Overwrite:
		if (!removeReleasingOpenFile(destPath))
		{
			QMessageBox::warning(dialogParent, QObject::tr("Error"), QObject::tr("Failed to overwrite existing file:\n%1").arg(destPath));
			return { Outcome::Import, path };
		}
		return { Outcome::Import, copyOrMove(dialogParent, path, destPath, isMove) };

	case FileCollisionDialog::Result::SkipAndDelete:
		if (!removeReleasingOpenFile(path))
			QMessageBox::warning(dialogParent, QObject::tr("Error"), QObject::tr("Failed to delete duplicate file:\n%1").arg(path));
		return { Outcome::Skip, {} };

	case FileCollisionDialog::Result::Skip:
		return { Outcome::Skip, {} };

	case FileCollisionDialog::Result::Cancel:
		break;
	}

	return { Outcome::KeepStaged, {} };
}

} // namespace

std::vector<Relocation> SourceRelocation::relocateIfNeeded(Library& library, QWidget* dialogParent, const QStringList& paths,
	Mode mode, const QString& destFolder)
{
	const bool relocate = mode != Mode::LeaveInPlace && ensureDestinationFolderExists(dialogParent, destFolder);

	std::vector<Relocation> relocations;
	relocations.reserve(static_cast<size_t>(paths.size()));
	for (const QString& path : paths)
		relocations.push_back(relocate ? performRelocation(library, dialogParent, path, mode, destFolder) : Relocation{ Outcome::Import, path });
	return relocations;
}
