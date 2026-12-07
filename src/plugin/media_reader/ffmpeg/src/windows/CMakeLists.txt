set(TARGET_NAME media_reader_ffmpeg_windows)

add_library(${TARGET_NAME} STATIC
	ffmpeg_stream_media_foundation.cpp
	mf_decoder.cpp
)
add_library(xstudio::media_reader::ffmpeg_windows ALIAS ${TARGET_NAME})

default_options_static(${TARGET_NAME})

target_compile_definitions(${TARGET_NAME} PRIVATE XSTUDIO_HAS_MEDIA_FOUNDATION=1)
target_include_directories(${TARGET_NAME}
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/..
		${FFMPEG_INCLUDE_DIRS}
)
# mfplat.dll is loaded at run time (see mf_decoder.cpp) so the plugin still
# loads on Windows N editions; mfuuid is only the GUID definitions.
target_link_libraries(${TARGET_NAME}
	PRIVATE
		xstudio::media_reader
		${FFMPEG_LIBRARIES}
		mfuuid
		d3d11
		dxgi
		ole32
)
target_link_directories(${TARGET_NAME} PRIVATE ${FFMPEG_LIBRARY_DIRS})

if(NOT ${USE_VCPKG})
	target_link_libraries(${TARGET_NAME}
		PRIVATE
			FFMPEG::avcodec
			FFMPEG::avformat
			FFMPEG::swscale
			FFMPEG::avutil
	)
endif()
