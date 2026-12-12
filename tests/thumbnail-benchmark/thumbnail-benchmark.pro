TEMPLATE = app
TARGET   = thumbnail_benchmark

QT = core gui multimedia

CONFIG += console
CONFIG -= app_bundle
CONFIG -= flat

include(../../global.pri)

Release:OUTPUT_DIR=release/
Debug:OUTPUT_DIR=debug/

DESTDIR     = ../../bin/$${OUTPUT_DIR}
OBJECTS_DIR = ../../build/$${OUTPUT_DIR}/$${TARGET}
MOC_DIR     = ../../build/$${OUTPUT_DIR}/$${TARGET}
UI_DIR      = ../../build/$${OUTPUT_DIR}/$${TARGET}
RCC_DIR     = ../../build/$${OUTPUT_DIR}/$${TARGET}

INCLUDEPATH += \
	../../Shared/src \
	../../qtutils \
	../../cpputils \
	../../cpp-template-utils

HEADERS += \
	FrameGrabbers.h \
	SystemFileCache.h \
	VideoProbe.h

SOURCES += \
	main.cpp \
	FrameGrabbers.cpp \
	SystemFileCache.cpp \
	VideoProbe.cpp

# GNU ld resolves left to right: shared before qtutils before cpputils
LIBS += -L$${DESTDIR} -lshared -lqtutils -lcpputils
# Unix only: MSBuild tracks link inputs itself
mac*|linux*|freebsd: PRE_TARGETDEPS += $${DESTDIR}/libshared.a $${DESTDIR}/libqtutils.a $${DESTDIR}/libcpputils.a
include(../../cpputils/dependencies.pri)
