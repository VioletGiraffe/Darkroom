#include "App/Application.h"
#include "App/MemoryLog.h"
#include "App/TestRun.h"
#include "Core/CpuThreadPool.h"
#include "Core/IoThreadPool.h"
#include "SharedSettings.h"
#include "Theme/Style.h"
#include "VideoDecoding/DecodeDispatcher.h"
#include "appimage/appimagedesktopentry.h"
#include "system/cpuinfo.hpp"
#include "system/memoryinfo.hpp"
#include "threading/thread_helpers.h"
#include "widgets/widgetutils.h"

DISABLE_COMPILER_WARNINGS
#include <QDebug>
#include <QDir>
#include <QIcon>
#include <QImageReader>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cstdint>

Application::EarlySetup::EarlySetup(int argc, char** argv) :
	isTestRun{ TestRun::requested(argc, argv) }
{
	installMemoryLog();
	if (isTestRun)
		TestRun::isolateSettings();
	Q_INIT_RESOURCE(shared);
	WidgetUtils::tagWindowsAsSrgb();
	CCrashHandler::setMinidumpsStorageFolderPath(QDir::tempPath().toStdWString());
}

Application::Application(int& argc, char** argv, const QString& name, const QString& version, const QString& iconPath) :
	_earlySetup{ argc, argv },
	_app{ argc, argv },
	_crashHandler{ [](const wchar_t* msg) { qInfo() << QString::fromWCharArray(msg); } }
{
	QApplication::setOrganizationName("VioletGiraffe");
	QApplication::setApplicationName(name);
	// The Linux desktop entry's file ID: each app's res/<id>.desktop is named after it
	QApplication::setDesktopFileName(name.toLower());
	QApplication::setApplicationVersion(version);
	QApplication::setWindowIcon(QIcon{ iconPath });

	const CpuCount cpuCount = CpuCount::get();
	qInfo().nospace().noquote() << name << ' ' << version << ", CPU: " << QString::fromStdString(cpuModelName()) << ", "
		<< cpuCount.physicalCoreCount() << " cores / " << cpuCount.logicalProcessorCount() << " threads";

	// Qt's decode cap of 256 MiB rejects 32-bit images over 67 MP: 8 GiB instead, but no more than half the RAM and no less than 1 GiB
	const uint64_t halfRamMib = (physicalMemoryBytes() / 2) >> 20;
	QImageReader::setAllocationLimit(static_cast<int>(std::min<uint64_t>(8192, std::max<uint64_t>(1024, halfRamMib))));

	initSharedSettings();
	Style::install();

	if (isTestRun())
		TestRun::scheduleVerdict();
	else
		AppImageDesktopEntry::refreshIfOutdated();
}

Application::~Application()
{
	// The video decode dispatcher enqueues on both pools
	VideoDecoding::finishDispatcher();
	// Image reads transition from the IO pool to the CPU pool, so IO has to be shut down first
	IoThreadPool::finishAllThreads();
	cpuThreadPool().finishAllThreads();
}
