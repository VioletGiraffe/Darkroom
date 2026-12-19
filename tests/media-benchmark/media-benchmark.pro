TEMPLATE = app
TARGET   = media_benchmark

QT = core gui multimedia

CONFIG += console
CONFIG -= app_bundle
CONFIG -= flat

include(../../global.pri)

# CONFIG+=prefer_nvidia_gpu (Windows): exports NvOptimusEnablement, so that an Optimus laptop decodes on its NVIDIA GPU
win32:prefer_nvidia_gpu: DEFINES += PREFER_NVIDIA_GPU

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
	../../cpp-template-utils \
	../../image-metadata/src \
	../../thin_io/src

HEADERS += \
	BenchmarkCommon.h \
	FrameGrabbers.h \
	ImageThumbnails.h \
	OscillationPreparation.h \
	RawRender.h \
	StreamInfo.h \
	SystemFileCache.h \
	TileCheck.h \
	VideoProbe.h \
	ViewerPreview.h

SOURCES += \
	main.cpp \
	BenchmarkCommon.cpp \
	FrameGrabbers.cpp \
	ImageThumbnails.cpp \
	OscillationPreparation.cpp \
	RawRender.cpp \
	StreamInfo.cpp \
	SystemFileCache.cpp \
	TileCheck.cpp \
	VideoProbe.cpp \
	ViewerPreview.cpp

# GNU ld resolves left to right: shared before the libraries it uses, qtutils before cpputils
LIBS += -L$${DESTDIR} -lshared -lqtutils -limage-metadata -limage-processing -lcpputils -lthin_io
# Unix only: MSBuild tracks link inputs itself
mac*|linux*|freebsd: PRE_TARGETDEPS += $${DESTDIR}/libshared.a $${DESTDIR}/libqtutils.a $${DESTDIR}/libimage-metadata.a $${DESTDIR}/libimage-processing.a \
	$${DESTDIR}/libcpputils.a $${DESTDIR}/libthin_io.a
# The image decoders: LibRaw, libjpeg-turbo, Little CMS
include(../../vcpkg.pri)
include(../../cpputils/dependencies.pri)
# StreamInfo.cpp calls VideoDecoding's libraries directly
include(../../ffmpeg-headers.pri)
