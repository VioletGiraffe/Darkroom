#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QObject>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <functional>

// macOS only: opens Quickroom's windows, since Finder passes the files it launches the app with as file-open requests,
// not as arguments. Also serves the requests Finder sends while the app runs: Open With, drops on the Dock icon.
class FileOpenRequests final : public QObject
{
public:
	using OpenWindow = std::function<void(const QString& path)>;

	// Once launch finishes, opens startupPath, else the first path requested during launch, else no path.
	FileOpenRequests(QString startupPath, OpenWindow openWindow);

private:
	bool eventFilter(QObject* watched, QEvent* event) override;
	void openStartupWindow();

	// Calls callback when AppKit has finished launching the app, at once if it has
	static void callWhenLaunchFinished(std::function<void()> callback);

	const QString _startupPath;
	const OpenWindow _openWindow;
	QString _requestedPath; // first path of the request being delivered
	bool _launchFinished = false;
};
