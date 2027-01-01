TEMPLATE = app
TARGET   = DarkroomTests

QT = core gui widgets testlib

CONFIG += console
CONFIG -= app_bundle
CONFIG -= flat

include(../global.pri)

Release:OUTPUT_DIR=release/
Debug:OUTPUT_DIR=debug/

DESTDIR  = ../bin/$${OUTPUT_DIR}
OBJECTS_DIR = ../build/$${OUTPUT_DIR}/$${TARGET}
MOC_DIR     = ../build/$${OUTPUT_DIR}/$${TARGET}
UI_DIR      = ../build/$${OUTPUT_DIR}/$${TARGET}
RCC_DIR     = ../build/$${OUTPUT_DIR}/$${TARGET}

INCLUDEPATH += \
	../Darkroom/src \
	../Quickroom/src \
	../Shared/src \
	../qtutils \
	../cpputils \
	../cpp-template-utils \
	../image-metadata/src \
	../image-metadata/tests/image-metadata_test \
	../image-processing

HEADERS += \
	TestHelpers.h \
	VideoFixtures.h \
	../image-metadata/tests/image-metadata_test/MetadataTestData.h \
	../Darkroom/src/Core/Library.h \
	../Quickroom/src/BatchConvert/BatchConvertPlan.h \
	../Quickroom/src/BatchConvert/ConvertedOriginals.h \
	../Quickroom/src/FolderListing.h

# The app sources under test are compiled in: they belong to an app, not to a library.
SOURCES += \
	main.cpp \
	BatchConvertPlanTests.cpp \
	ConvertedOriginalsTests.cpp \
	PersistenceTests.cpp \
	CatalogTests.cpp \
	CatalogIntegrityTests.cpp \
	UtilsTests.cpp \
	FolderListingTests.cpp \
	FolderPreviewTests.cpp \
	GridZoomTests.cpp \
	OscillationCurveTests.cpp \
	OscillationRequestTests.cpp \
	ImageMetadataTests.cpp \
	ImageInfoRowsTests.cpp \
	MediaDetailsTests.cpp \
	ImageDecodingTests.cpp \
	ImageEncodingTests.cpp \
	ColorManagementTests.cpp \
	VideoDecodingTests.cpp \
	VideoSplittingTests.cpp \
	PreviousFrameSearchTests.cpp \
	CancellingProgressDialogTests.cpp \
	../image-metadata/tests/image-metadata_test/ExifTests.cpp \
	../image-metadata/tests/image-metadata_test/JpegTests.cpp \
	../image-metadata/tests/image-metadata_test/MetadataRowsTests.cpp \
	../image-metadata/tests/image-metadata_test/TiffPreviewsTests.cpp \
	../image-metadata/tests/image-metadata_test/XmpTests.cpp \
	../Darkroom/src/Core/Catalog.cpp \
	../Darkroom/src/Core/CatalogIntegrity.cpp \
	../Darkroom/src/Core/Library.cpp \
	../Darkroom/src/Core/MetadataStore.cpp \
	../Quickroom/src/BatchConvert/BatchConvertPlan.cpp \
	../Quickroom/src/BatchConvert/ConvertedOriginals.cpp \
	../Quickroom/src/FolderListing.cpp

RESOURCES += ../image-metadata/tests/image-metadata_test/data/samples.qrc
# Opened in place: FFmpeg reads a path, not a resource
DEFINES += TEST_VIDEOS_DIR=\\\"$$PWD/data/video\\\"

# GNU ld resolves left to right: shared before the libraries it uses, qtutils before cpputils
LIBS += -L$${DESTDIR} -lshared -lqtutils -limage-metadata -limage-processing -lcpputils -lthin_io
# Unix only: MSBuild tracks link inputs itself
mac*|linux*|freebsd: PRE_TARGETDEPS += $${DESTDIR}/libshared.a $${DESTDIR}/libqtutils.a $${DESTDIR}/libimage-metadata.a $${DESTDIR}/libimage-processing.a \
	$${DESTDIR}/libcpputils.a $${DESTDIR}/libthin_io.a
include(../vcpkg.pri)
# Catalog's name check
include(../file-operations/libraries/fileoperations.pri)
include(../cpputils/dependencies.pri)

win*:LIBS += -lUser32
