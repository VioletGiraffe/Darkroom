#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#ifdef _WIN32
// Before FFmpeg's extern "C" block: these headers declare C++ templates
#include <d3d9.h>
#include <dxva2api.h>
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#ifdef _WIN32
#include <libavutil/hwcontext_dxva2.h>
#elif defined(__linux__)
#include <libavutil/hwcontext_vaapi.h>
#endif
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#include <QString>
RESTORE_COMPILER_WARNINGS

// Qt Multimedia's own FFmpeg libraries, loaded at run time from Qt's folder: nothing links them.
// The calls go through function pointers typed by the FFmpeg headers this build uses (see 3rdparty-submodules/ffmpeg-headers/README.md), whose major
// versions the libraries must share.
// Only VideoDecoding and the media benchmark's StreamInfo.cpp include this header: FFmpeg's headers stay out of everything else.

// X(library, function) for every function called
#define LIBAV_FUNCTIONS(X) \
	X(avutil, av_frame_alloc) \
	X(avutil, av_frame_free) \
	X(avutil, av_frame_ref) \
	X(avutil, av_frame_clone) \
	X(avutil, av_buffer_is_writable) \
	X(avutil, av_frame_unref) \
	X(avutil, av_dict_get) \
	X(avutil, av_display_rotation_get) \
	X(avutil, av_strerror) \
	X(avutil, av_buffer_ref) \
	X(avutil, av_hwdevice_ctx_create) \
	X(avutil, av_hwdevice_find_type_by_name) \
	X(avutil, av_hwdevice_get_type_name) \
	X(avutil, av_hwframe_transfer_data) \
	X(avutil, av_pix_fmt_desc_get) \
	X(avutil, av_version_info) \
	X(avcodec, avcodec_get_name) \
	X(avcodec, avcodec_profile_name) \
	X(avcodec, avcodec_get_hw_config) \
	X(avcodec, av_codec_iterate) \
	X(avcodec, av_codec_is_decoder) \
	X(avcodec, avcodec_alloc_context3) \
	X(avcodec, avcodec_free_context) \
	X(avcodec, avcodec_parameters_to_context) \
	X(avcodec, avcodec_parameters_alloc) \
	X(avcodec, avcodec_parameters_copy) \
	X(avcodec, avcodec_parameters_free) \
	X(avcodec, avcodec_open2) \
	X(avcodec, avcodec_send_packet) \
	X(avcodec, avcodec_receive_frame) \
	X(avcodec, avcodec_flush_buffers) \
	X(avcodec, av_packet_alloc) \
	X(avcodec, av_packet_clone) \
	X(avcodec, av_packet_free) \
	X(avcodec, av_packet_unref) \
	X(avcodec, av_packet_side_data_get) \
	X(avcodec, av_parser_init) \
	X(avcodec, av_parser_parse2) \
	X(avcodec, av_parser_close) \
	X(avformat, avformat_open_input) \
	X(avformat, avformat_close_input) \
	X(avformat, avformat_find_stream_info) \
	X(avformat, av_find_best_stream) \
	X(avformat, av_seek_frame) \
	X(avformat, av_read_frame) \
	X(avformat, av_guess_sample_aspect_ratio) \
	X(swscale, sws_getContext) \
	X(swscale, sws_freeContext) \
	X(swscale, sws_scale) \
	X(swscale, sws_isSupportedInput) \
	X(swscale, sws_setColorspaceDetails) \
	X(swscale, sws_getCoefficients)

struct LibavLibraries
{
#define LIBAV_FUNCTION_POINTER(library, function) decltype(&::function) function = nullptr;
	LIBAV_FUNCTIONS(LIBAV_FUNCTION_POINTER)
#undef LIBAV_FUNCTION_POINTER

	QString unavailableReason; // empty when every function above is resolved
};

// Loads the libraries on the first call; thread-safe. The result lives for the process.
[[nodiscard]] const LibavLibraries& loadLibavLibraries();
