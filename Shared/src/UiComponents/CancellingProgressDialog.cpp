#include "UiComponents/CancellingProgressDialog.h"

DISABLE_COMPILER_WARNINGS
#include <QCloseEvent>
#include <QPushButton>
RESTORE_COMPILER_WARNINGS

CancellingProgressDialog::CancellingProgressDialog(const QString& title, const QString& labelText, int steps, QWidget* parent)
	: QProgressDialog(labelText, QString{}, 0, steps, parent), _cancelButton{ new QPushButton(tr("Cancel")) }
{
	setWindowTitle(title);
	// Takes ownership, and adds the Esc shortcut. Must be the only cancel button set, hence the null text above: each one adds its own shortcut, and
	// Qt activates neither of two shortcuts with the same key.
	setCancelButton(_cancelButton);
	setModal(true);
	setMinimumDuration(0);
	// Reaching the last step neither hides the dialog nor resets it
	setAutoClose(false);
	setAutoReset(false);

	// canceled() comes from the button and from Esc. Its default slot, cancel(), hides the dialog.
	// The slot is not named: Qt makes that connection by SIGNAL and SLOT, which a disconnect by the slot's function pointer does not match.
	disconnect(this, &QProgressDialog::canceled, this, nullptr);
	connect(this, &QProgressDialog::canceled, this, [this] { requestCancel(); });
}

void CancellingProgressDialog::reject()
{
	requestCancel();
}

void CancellingProgressDialog::closeEvent(QCloseEvent* event)
{
	requestCancel();
	event->ignore();
}

void CancellingProgressDialog::requestCancel()
{
	if (_cancelled.exchange(true))
		return;
	setLabelText(tr("Cancelling..."));
	_cancelButton->setEnabled(false);
}
