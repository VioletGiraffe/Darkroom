#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QProgressDialog>
RESTORE_COMPILER_WARNINGS

#include <atomic>

class QPushButton;

// A modal progress dialog for an operation its creator waits for on the GUI thread, processing events meanwhile.
// Cancel, Esc and the close button do not hide it: it stays up, saying that it is cancelling, until its creator destroys it once the operation has
// returned. A hidden dialog would end its modality while events are still processed, and one of them could then close the window that owns the
// dialog, with the creator's caller still on the stack.
class CancellingProgressDialog final : public QProgressDialog
{
public:
	// Progress runs from 0 to steps.
	CancellingProgressDialog(const QString& title, const QString& labelText, int steps, QWidget* parent);

	// Set once the user asked to cancel; the operation reads it from its own threads. wasCanceled() stays false.
	[[nodiscard]] const std::atomic<bool>& cancelled() const { return _cancelled; }

	// QDialog's Esc
	void reject() override;

protected:
	void closeEvent(QCloseEvent* event) override;

private:
	void requestCancel();

	std::atomic<bool> _cancelled = false;
	QPushButton* _cancelButton;
};
