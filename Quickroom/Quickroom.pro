TEMPLATE = app
TARGET   = Quickroom
VERSION  = 0.1.0
# Surface the version to C++ as a bare token (stringized in main.cpp -> QApplication::applicationVersion()).
DEFINES += QUICKROOM_VERSION=$$VERSION

!versionAtLeast(QT_VERSION, 6.8.0): error("Quickroom requires Qt 6.8 or newer.")

QMAKE_TARGET_PRODUCT     = Quickroom
# FileDescription: the name Task Manager and Open With display
QMAKE_TARGET_DESCRIPTION = Quickroom
QMAKE_TARGET_COMPANY     = VioletGiraffe
QMAKE_TARGET_COPYRIGHT   = Copyright (C) 2026 VioletGiraffe

QT = core gui widgets multimedia multimediawidgets svg

CONFIG -= flat

include(../global.pri)

Release:OUTPUT_DIR=release/
Debug:OUTPUT_DIR=debug/

DESTDIR  = ../bin/$${OUTPUT_DIR}
OBJECTS_DIR = ../build/$${OUTPUT_DIR}/$${TARGET}
MOC_DIR     = ../build/$${OUTPUT_DIR}/$${TARGET}
UI_DIR      = ../build/$${OUTPUT_DIR}/$${TARGET}
RCC_DIR     = ../build/$${OUTPUT_DIR}/$${TARGET}

###################################################
#               INCLUDEPATH
###################################################

INCLUDEPATH += \
	src \
	../Shared/src \
	../qtutils \
	../cpputils \
	../cpp-template-utils \
	../image-metadata/src \
	../image-processing \
	../thin_io/src

###################################################
#                 SOURCES
###################################################

HEADERS += $$files(src/*.h, true)

SOURCES += $$files(src/*.cpp, true)

RESOURCES += res/quickroom.qrc

###################################################
#                 LIBS
###################################################

# GNU ld resolves left to right: shared before the libraries it uses, magic-alignment before the cpputils thread pool
LIBS += -L$${DESTDIR} -lshared -lqtutils -lmagic-alignment -limage-metadata -lcpputils -limage-processing
# Unix only: MSBuild tracks link inputs itself
mac*|linux*|freebsd: PRE_TARGETDEPS += $${DESTDIR}/libshared.a $${DESTDIR}/libqtutils.a $${DESTDIR}/libmagic-alignment.a \
	$${DESTDIR}/libimage-metadata.a $${DESTDIR}/libcpputils.a $${DESTDIR}/libimage-processing.a
include(../vcpkg.pri)
# The copy/move engine, its dialogs and folder listing, with their dependencies
include(../file-operations/libraries/fileoperationsui.pri)
include(../cpputils/dependencies.pri)

###################################################
#    Platform-specific libs, sources and resources
###################################################

win*{
	LIBS += -lUser32
	RC_ICONS = res/quickroom.ico
}

mac*{
	LIBS += -framework AppKit
	LIBS += -framework CoreServices -framework CoreFoundation # thin_io's directory_watcher: FSEvents and CF types
	ICON = res/quickroom.icns
	QMAKE_INFO_PLIST = res/Info.plist
	# qmake's rule for the bundle's Info.plist lists no prerequisite: without this one, only a clean build picks up edits
	infoPlistDependency.target = $$clean_path($${DESTDIR}/$${TARGET}.app/Contents/Info.plist)
	infoPlistDependency.depends = $$QMAKE_INFO_PLIST
	QMAKE_EXTRA_TARGETS += infoPlistDependency
	OBJECTIVE_SOURCES += $$files(src/*.mm, true)
}

linux*|freebsd{
	QT += dbus   # qtutils' revealInFileManager() calls org.freedesktop.FileManager1 here
}
