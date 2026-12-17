# FFmpeg's headers for VideoDecoding's LibavLibraries.h, matching the FFmpeg that Qt Multimedia runs on: a system Qt runs on the distribution's FFmpeg,
# every other Qt on its bundled one, which ffmpeg-headers matches
linux*:equals($$[QT_INSTALL_PREFIX], /usr) {
	FFMPEG_PACKAGES = libavcodec libavformat libavutil libswresample libswscale
	!system(pkg-config --exists $$FFMPEG_PACKAGES): error("FFmpeg's development headers are missing: install libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev")
	QMAKE_CXXFLAGS += $$system(pkg-config --cflags-only-I $$FFMPEG_PACKAGES)
} else {
	INCLUDEPATH += $$PWD/3rdparty-submodules/ffmpeg-headers/include
}
