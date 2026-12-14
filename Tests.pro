TEMPLATE = subdirs

# Tests are their own project: Darkroom.pro, and the solution generated from it, is the apps and their libraries.
# The libraries the tests link are built here, so the test binary builds and runs even when the apps' own code does not compile.
SUBDIRS += cpputils qtutils Shared image-metadata image-processing thin_io fileoperations tests thumbnailbenchmark

fileoperations.subdir = file-operations/libraries/fileoperations
thumbnailbenchmark.subdir = tests/thumbnail-benchmark

qtutils.depends = cpputils
tests.depends = cpputils qtutils Shared image-metadata image-processing thin_io fileoperations
thumbnailbenchmark.depends = cpputils qtutils Shared image-metadata image-processing thin_io
