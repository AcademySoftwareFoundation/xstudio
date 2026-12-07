include(CTest)

# COMPONENTS required: bare find_package(FFMPEG) leaves INCLUDE_DIRS/LIBRARIES empty.
find_package(FFMPEG REQUIRED COMPONENTS avcodec avformat swscale avutil swresample)

add_executable(ffmpeg_test ffmpeg_test.cpp)
default_options_gtest(ffmpeg_test)
target_link_libraries(ffmpeg_test
	PUBLIC
		xstudio::media_reader::ffmpeg
		xstudio::utility
		xstudio::json_store
		xstudio::global_store
		xstudio::media
		xstudio::playhead
		xstudio::timeline
		xstudio::colour_pipeline
		xstudio::global
		fmt::fmt
		${GTEST_LDFLAGS}
		${FFMPEG_LIBRARIES}
)
target_include_directories(ffmpeg_test
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        $<$<PLATFORM_ID:Darwin>:${CMAKE_CURRENT_SOURCE_DIR}/../src/macos>
        ${FFMPEG_INCLUDE_DIRS}
)
target_link_directories(ffmpeg_test PRIVATE ${FFMPEG_LIBRARY_DIRS})

# Media written by videotoolbox_media/generate.sh (tests needing it skip when absent)
target_compile_definitions(ffmpeg_test
    PRIVATE VT_TEST_MEDIA_DIR="${CMAKE_BINARY_DIR}/test_media/videotoolbox"
    PRIVATE $<$<PLATFORM_ID:Darwin>:XSTUDIO_HAS_VIDEOTOOLBOX=1>
)

add_test(ffmpeg_tests ffmpeg_test)

set_target_properties(ffmpeg_test PROPERTIES LINK_DEPENDS_NO_SHARED true)

if(WIN32)
	# Media Foundation decode backend. MfDecoder isn't exported from the plugin,
	# so the test links its static library directly.
	add_executable(media_foundation_test media_foundation_test.cpp)
	default_options_gtest(media_foundation_test)
	target_link_libraries(media_foundation_test
		PUBLIC
			xstudio::media_reader::ffmpeg
			xstudio::media_reader::ffmpeg_windows
			xstudio::media_reader
			xstudio::utility
			fmt::fmt
			${GTEST_LDFLAGS}
			${FFMPEG_LIBRARIES}
	)
	target_include_directories(media_foundation_test
		PRIVATE
			${CMAKE_CURRENT_SOURCE_DIR}/../src
			${CMAKE_CURRENT_SOURCE_DIR}/../src/windows
			${FFMPEG_INCLUDE_DIRS}
	)
	target_link_directories(media_foundation_test PRIVATE ${FFMPEG_LIBRARY_DIRS})
	# Override at run time with XSTUDIO_MF_TEST_MEDIA_DIR / XSTUDIO_MF_VARIANTS_DIR.
	target_compile_definitions(media_foundation_test
		PRIVATE MF_TEST_MEDIA_DIR="${CMAKE_BINARY_DIR}/test_media/media_foundation"
		PRIVATE MF_VARIANTS_DIR="${CMAKE_BINARY_DIR}/test_media/media_foundation_variants"
	)
	add_test(media_foundation_tests media_foundation_test)
endif()
