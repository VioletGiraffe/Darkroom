# Standalone: neither Darkroom.pro nor Tests.pro builds it. See docs/build.md.
TEMPLATE = app
TARGET   = libraw_info

CONFIG -= qt app_bundle
CONFIG += console

include(../../global.pri)

Release:OUTPUT_DIR=release/
Debug:OUTPUT_DIR=debug/

DESTDIR     = ../../bin/$${OUTPUT_DIR}
OBJECTS_DIR = ../../build/$${OUTPUT_DIR}/$${TARGET}

SOURCES += main.cpp

# Shared's header-only MakerNotePreview.h, and the warnings macros it uses
INCLUDEPATH += ../../Shared/src ../../cpp-template-utils

include(../../vcpkg.pri)
