#pragma once

#include "BatchConvert/BatchConvertJob.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDialog>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <cstddef>
#include <cstdint>
#include <vector>

class QAction;
class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class SegmentedToggle;

// The resize and format conversion of a set of images: the images and the options, then the progress. The options and the window geometry persist.
// Dropped images join the set until the conversion starts. Then the list shows each image's progress.
// While the conversion runs, closing the dialog cancels it; the dialog closes once the targets in flight end.
class BatchConvertDialog final : public QDialog
{
public:
	// Opens a self-deleting dialog for imagePaths. Parentless: closing the browser must not end a running conversion.
	static void showForImages(const QStringList& imagePaths);

	void done(int result) override;
	void reject() override;

protected:
	void closeEvent(QCloseEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragMoveEvent(QDragMoveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	explicit BatchConvertDialog(const QStringList& imagePaths);

	// Skips the images already listed
	void addImages(const QStringList& paths);
	void removeSelectedImages();
	[[nodiscard]] QStringList imagePaths() const;
	void updateForImageCount();

	void loadOptions();
	void saveOptions() const;
	[[nodiscard]] BatchConvert::Options options() const;
	void updateControls();

	void startConversion();
	void showTargetStarted(size_t targetIndex);
	void showTargetEnded(const BatchConvert::TargetResult& result);
	void showFinished();
	void deleteConvertedOriginals();
	void listProblem(const QString& sourcePath, const QString& problem);
	// The progress, or the summary when finished; then the size the written images saved
	[[nodiscard]] QString statusText(bool finished) const;

private:
	// The list's row of each image is its target's index
	QListWidget* _imageList = nullptr;
	QAction* _removeAction = nullptr;
	QLabel* _dropHint = nullptr;
	QWidget* _optionsArea = nullptr;
	QGroupBox* _resizeGroup = nullptr;
	SegmentedToggle* _fitToggle = nullptr;
	QSpinBox* _widthBox = nullptr;
	QSpinBox* _heightBox = nullptr;
	SegmentedToggle* _directionToggle = nullptr;
	QCheckBox* _adaptToOrientationBox = nullptr;
	QComboBox* _formatBox = nullptr;
	QSpinBox* _qualityBox = nullptr;
	QComboBox* _subsamplingBox = nullptr;
	QCheckBox* _removeMetadataBox = nullptr;
	QRadioButton* _subfolderButton = nullptr;
	QRadioButton* _folderButton = nullptr;
	QRadioButton* _sourceFolderButton = nullptr;
	QLineEdit* _subfolderEdit = nullptr;
	QLineEdit* _folderEdit = nullptr;
	QPushButton* _browseButton = nullptr;
	QCheckBox* _deleteOriginalsBox = nullptr;

	QProgressBar* _progressBar = nullptr;
	QLabel* _statusLabel = nullptr;
	QPlainTextEdit* _problemList = nullptr;
	QPushButton* _startButton = nullptr;
	QPushButton* _closeButton = nullptr;

	BatchConvert::Job* _job = nullptr;
	bool _started = false; // the images and the options are fixed from then on
	std::vector<BatchConvert::TargetResult> _results; // of the targets ended
	int _targetCount = 0;
	int _endedCount = 0;
	int _writtenCount = 0;
	int _skippedCount = 0;
	int _failedCount = 0;
	int _problemCount = 0; // written with a problem
	qsizetype _deletedOriginalCount = 0;
	int64_t _writtenSourceBytes = 0;
	int64_t _writtenOutputBytes = 0;
	bool _closeOnFinish = false;
};
