#define NO_TEST_MAIN
#include "3rdparty/catch2/test_main.hpp"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QApplication>
#include <QtEnvironmentVariables>
RESTORE_COMPILER_WARNINGS

int main(int argc, char* argv[])
{
	// Widgets under test show no windows, and need no display
	if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	return runCatchSession(argc, argv);
}
