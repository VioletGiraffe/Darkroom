#include "FileOpenRequests.h"

DISABLE_COMPILER_WARNINGS
#include <QCoreApplication>
#include <QEvent>
#include <QFileOpenEvent>
RESTORE_COMPILER_WARNINGS

#include <utility>

#import <AppKit/AppKit.h>

FileOpenRequests::FileOpenRequests(QString startupPath, OpenWindow openWindow) :
	_startupPath{ std::move(startupPath) },
	_openWindow{ std::move(openWindow) }
{
	// QFileOpenEvent is sent to the application object
	QCoreApplication::instance()->installEventFilter(this);
	callWhenLaunchFinished([this] { openStartupWindow(); });
}

bool FileOpenRequests::eventFilter(QObject* watched, QEvent* event)
{
	if (event->type() != QEvent::FileOpen)
		return QObject::eventFilter(watched, event);

	// A request delivers all its files before the event loop runs again, so only its first one opens: see QUICKROOM.md, Startup.
	if (_requestedPath.isEmpty())
	{
		_requestedPath = static_cast<QFileOpenEvent*>(event)->file();
		if (_launchFinished) // else openStartupWindow() takes it
			QMetaObject::invokeMethod(this, [this] { _openWindow(std::exchange(_requestedPath, {})); }, Qt::QueuedConnection);
	}
	return true;
}

void FileOpenRequests::openStartupWindow()
{
	_launchFinished = true;
	const QString requestedPath = std::exchange(_requestedPath, {});
	_openWindow(_startupPath.isEmpty() ? requestedPath : _startupPath);
}

void FileOpenRequests::callWhenLaunchFinished(std::function<void()> callback)
{
	if (NSRunningApplication.currentApplication.finishedLaunching)
	{
		callback();
		return;
	}

	// AppKit delivers the file-open requests a launch comes with before this notification
	NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
	__block id observer = [center addObserverForName:NSApplicationDidFinishLaunchingNotification object:nil queue:nil usingBlock:^(NSNotification*) {
		callback();
		// Last: removing the observer may release this block and its copy of callback
		[center removeObserver:observer];
	}];
}
