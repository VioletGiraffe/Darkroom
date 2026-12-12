# Standalone: neither Darkroom.pro nor Tests.pro builds it. See docs/build.md.
TEMPLATE = app
TARGET   = jpeg_transcode

CONFIG -= qt app_bundle
CONFIG += console

include(../../global.pri)

Release:OUTPUT_DIR=release/
Debug:OUTPUT_DIR=debug/

DESTDIR     = ../../bin/$${OUTPUT_DIR}
OBJECTS_DIR = ../../build/$${OUTPUT_DIR}/$${TARGET}

SOURCES += main.cpp

include(../../vcpkg.pri)

win*:DEFINES += _CRT_SECURE_NO_WARNINGS

linux*|mac*|freebsd:QMAKE_CXXFLAGS_WARN_ON = -Wall -Wextra
