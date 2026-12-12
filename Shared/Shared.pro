# Code used by both Darkroom and Quickroom, compiled once for both.
TEMPLATE = lib
TARGET   = shared
CONFIG += staticlib

QT = core gui widgets multimedia multimediawidgets svg
QT += core-private   # Theme/Style.cpp includes qtutils theme/cthemeiconhandler.h (private QAbstractFileEngineHandler)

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
	../qtutils \
	../cpputils \
	../cpp-template-utils \
	../image-metadata/src \
	../image-processing \
	../magic-alignment/src \
	../thin_io/src \
	../file-operations

include(../vcpkg.pri)

# FFmpeg's headers for VideoDecoding, matching the FFmpeg that Qt Multimedia runs on: a system Qt runs on the distribution's FFmpeg,
# every other Qt on its bundled one, which ffmpeg-headers matches
linux*:equals($$[QT_INSTALL_PREFIX], /usr) {
	FFMPEG_PACKAGES = libavcodec libavformat libavutil libswresample libswscale
	!system(pkg-config --exists $$FFMPEG_PACKAGES): error("FFmpeg's development headers are missing: install libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev")
	QMAKE_CXXFLAGS += $$system(pkg-config --cflags-only-I $$FFMPEG_PACKAGES)
} else {
	INCLUDEPATH += ../3rdparty-submodules/ffmpeg-headers/include
}

###################################################
#                 SOURCES
###################################################

HEADERS += \
	$$files(src/*.h, true) \
	$$files(src/*.hpp, true)


SOURCES += $$files(src/*.cpp, true)

# A static library's resources need Q_INIT_RESOURCE(shared) in each app's main().
RESOURCES += res/shared.qrc

#DEFINES += PROFILING_ENABLED=1
