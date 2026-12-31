#include "UiComponents/CancellingProgressDialog.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QApplication>
#include <QPushButton>
#include <QTest>
#include <QWidget>
RESTORE_COMPILER_WARNINGS

#include <string>

TEST_CASE("CancellingProgressDialog: stays up and modal after every way to cancel", "[cancellingdialog]")
{
	const std::string way = GENERATE(as<std::string>{}, "button", "Esc", "close button");
	CAPTURE(way);

	QWidget owner;
	owner.show();
	CancellingProgressDialog dialog{ "title", "Working...", 100, &owner };
	dialog.show();
	REQUIRE(QTest::qWaitForWindowActive(&dialog));
	dialog.setValue(10);
	REQUIRE(!dialog.cancelled());

	if (way == "button")
	{
		auto* button = dialog.findChild<QPushButton*>();
		REQUIRE(button);
		button->click();
	}
	else if (way == "Esc")
		QTest::keyClick(&dialog, Qt::Key_Escape);
	else
		dialog.close();

	// Before any setValue(): that would show a hidden dialog again
	CHECK(dialog.isVisible());
	CHECK(QApplication::activeModalWidget() == &dialog);
	CHECK(dialog.cancelled());
	CHECK(dialog.labelText() == "Cancelling...");
	// The operation goes on reporting until it notices
	for (const int value : { 10, 50, 100 })
	{
		dialog.setValue(value);
		QApplication::processEvents();
		CHECK(dialog.isVisible());
		CHECK(QApplication::activeModalWidget() == &dialog);
	}
}
