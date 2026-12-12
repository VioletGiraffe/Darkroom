# Standalone: neither Darkroom.pro nor Tests.pro builds it. See docs/build.md.
TEMPLATE = app
TARGET   = jpeg_transcode

CONFIG -= qt app_bundle
CONFIG += strict_c++ console

mac* | linux* | freebsd {
	CONFIG(release, debug|release):CONFIG *= Release optimize_full
	CONFIG(debug, debug|release):CONFIG *= Debug
}

include(../../global.pri)

Release:OUTPUT_DIR=release/
Debug:OUTPUT_DIR=debug/

DESTDIR     = ../../bin/$${OUTPUT_DIR}
OBJECTS_DIR = ../../build/$${OUTPUT_DIR}/$${TARGET}

SOURCES += main.cpp

include(../../vcpkg.pri)

win*{
	QMAKE_CXXFLAGS += /std:c++latest /permissive- /Zc:__cplusplus /FS
	QMAKE_CXXFLAGS_WARN_ON = /W4
	DEFINES += _CRT_SECURE_NO_WARNINGS
}

linux*|mac*|freebsd {
	QMAKE_CXXFLAGS_WARN_ON = -Wall -Wextra
	Release:DEFINES += NDEBUG=1
}
