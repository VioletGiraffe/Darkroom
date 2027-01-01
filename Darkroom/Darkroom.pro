TEMPLATE = app
TARGET   = Darkroom
VERSION  = 1.0.0
# Surface the version to C++ as a bare token (stringized in main.cpp -> QApplication::applicationVersion()).
DEFINES += DARKROOM_VERSION=$$VERSION

!versionAtLeast(QT_VERSION, 6.8.0): error("Darkroom requires Qt 6.8 or newer.")

QMAKE_TARGET_PRODUCT     = Darkroom
# FileDescription: the name Task Manager and Open With display
QMAKE_TARGET_DESCRIPTION = Darkroom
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
	../image-processing

###################################################
#                 SOURCES
###################################################

HEADERS += $$files(src/*.h, true)

SOURCES += $$files(src/*.cpp, true)

RESOURCES += res/resources.qrc

###################################################
#                 LIBS
###################################################

# GNU ld resolves left to right: shared before the libraries it uses, magic-alignment before the cpputils thread pool
LIBS += -L$${DESTDIR} -lshared -lqtutils -lmagic-alignment -limage-metadata -lcpputils -limage-processing -lthin_io
# Unix only: MSBuild tracks link inputs itself
mac*|linux*|freebsd: PRE_TARGETDEPS += $${DESTDIR}/libshared.a $${DESTDIR}/libqtutils.a $${DESTDIR}/libmagic-alignment.a \
	$${DESTDIR}/libimage-metadata.a $${DESTDIR}/libcpputils.a $${DESTDIR}/libimage-processing.a $${DESTDIR}/libthin_io.a
include(../vcpkg.pri)
# Inline rename and its user-facing texts
include(../file-operations/libraries/fileoperationsui.pri)
include(../cpputils/dependencies.pri)

###################################################
#    Platform-specific libs and resources
###################################################

win*{
	#LIBS += -lole32 -lShell32 -lUser32
	LIBS += -lUser32
	RC_ICONS = res/darkroom.ico
}

mac*{
	LIBS += -framework AppKit
	ICON = res/darkroom.icns
	include(../info-plist.pri)
}

linux*|freebsd{
	QT += dbus   # qtutils' revealInFileManager() calls org.freedesktop.FileManager1 here
}
