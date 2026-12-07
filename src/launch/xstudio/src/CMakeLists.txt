project(xstudio VERSION ${XSTUDIO_GLOBAL_VERSION} LANGUAGES CXX)

find_package(OpenGL REQUIRED)
find_package(GLEW REQUIRED)
find_package(Qt6 COMPONENTS Core Quick Gui Widgets OpenGL OpenGLWidgets Svg REQUIRED)
find_package(OpenSSL)
find_package(ZLIB)
find_package(fmt REQUIRED)

if(BUILD_WEBENGINE)
	find_package(Qt6 COMPONENTS WebEngineQuick REQUIRED)
endif()

if(NOT ${OTIO_SUBMODULE})
	find_package(OpenTime REQUIRED)
	find_package(OpenTimelineIO REQUIRED)
else()
	include_directories(${CMAKE_SOURCE_DIR}/extern/otio/OpenTimelineIO/src)
endif()

# The reworked crash report is only built and tested on Linux so far; Windows
# and MacOS keep the previous handler, see the platform files.
if(WIN32)
set(SOURCES
	xstudio.cpp
	platform/windows/crash_handler.cpp
	xstudio_win_resource.rc
	../../../../ui/qml/xstudio/qml.qrc
	)
elseif(APPLE)
set(SOURCES
	xstudio.cpp
	platform/macos/crash_handler.cpp
	../../../../ui/qml/xstudio/qml.qrc
	)
else()
set(SOURCES
	xstudio.cpp
	crash_report.cpp
	platform/posix/crash_handler.cpp
	../../../../ui/qml/xstudio/qml.qrc
	)
endif()
if(WIN32)
    # Add the /bigobj option for xstudio.cpp
    set_source_files_properties(xstudio.cpp PROPERTIES COMPILE_FLAGS "/bigobj")
endif()

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

add_executable(${PROJECT_NAME} ${SOURCES})

configure_file(.clang-tidy .clang-tidy)

if(NOT WIN32)
	configure_file(xstudio.sh.in xstudio.sh @ONLY)
endif()

default_options_local(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# the crash report names the build; the hash is taken when cmake runs
find_package(Git QUIET)
set(XSTUDIO_GIT_HASH "unknown")
if(GIT_FOUND)
	execute_process(
		COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
		OUTPUT_VARIABLE _git_hash
		OUTPUT_STRIP_TRAILING_WHITESPACE
		RESULT_VARIABLE _git_result
		ERROR_QUIET)
	if(_git_result EQUAL 0)
		set(XSTUDIO_GIT_HASH "${_git_hash}")
	endif()
endif()
target_compile_definitions(${PROJECT_NAME}
	PRIVATE
		XSTUDIO_GIT_HASH="${XSTUDIO_GIT_HASH}"
		XSTUDIO_BUILD_TYPE="$<CONFIG>")

target_link_libraries(${PROJECT_NAME}
	PRIVATE
		xstudio::caf_utility
		xstudio::global
		xstudio::ui::model_data
		xstudio::ui::opengl::viewport
		xstudio::ui::qml::bookmark
		xstudio::ui::qml::conform
		xstudio::ui::qml::embedded_python
		xstudio::ui::qml::global_store
		xstudio::ui::qml::helper
		xstudio::ui::qml::log
		xstudio::ui::qml::session
		xstudio::ui::qml::studio
		xstudio::ui::qml::viewport
		xstudio::ui::qt::viewport_widget
		xstudio::ui::viewport
		xstudio::media
		xstudio::media_reader
		xstudio::utility
		fmt::fmt
	PUBLIC
		fmt::fmt
		spdlog::spdlog
		CAF::core
		CAF::io
		$<$<BOOL:${NVIDIA_HACK}>:GLdispatch>
		# quickfuture
		OTIO::opentime
		OTIO::opentimelineio
		Qt6::Core
		Qt6::Gui
		Qt6::Quick
		Qt6::OpenGLWidgets
		Qt6::Widgets
		Qt6::Svg
		OpenSSL::SSL
		ZLIB::ZLIB
)

if(BUILD_WEBENGINE)
	target_link_libraries(${PROJECT_NAME} PRIVATE Qt6::WebEngineQuick)
	target_compile_definitions(${PROJECT_NAME} PRIVATE BUILD_WEBENGINE)
endif()

if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE dbghelp) # add psapi with the reworked handler
elseif(NOT APPLE)
	target_link_libraries(${PROJECT_NAME} PUBLIC uuid ${CMAKE_DL_LIBS})
endif()

if(WIN32)

	set_target_properties(${PROJECT_NAME}
		PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
		OUTPUT_NAME "${PROJECT_NAME}"
		VS_DEBUGGER_ENVIRONMENT XSTUDIO_ROOT=${CMAKE_BINARY_DIR}/bin/$<$<CONFIG:Debug>:Debug>$<$<CONFIG:Release>:Release>
		LINK_DEPENDS_NO_SHARED true
	)

	install(TARGETS ${PROJECT_NAME}
        RUNTIME DESTINATION bin)

	# install FFMPEG and all dependencies into target bin folder
	file(GLOB FFMPEG_COMPONENTS ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/ffmpeg/*)
	install(FILES ${FFMPEG_COMPONENTS} DESTINATION bin)

	# Note: windeployqt for Windows is run from scripts/qt_install so it executes
	# after all other install rules have populated the install tree.

	# Generate a dev-only launcher that puts Qt's bin dir on PATH, so xstudio
	# can be run from the build tree without a windeployqt pass.
	get_target_property(_qmake_executable Qt6::qmake IMPORTED_LOCATION)
	get_filename_component(_qt_bin_dir "${_qmake_executable}" DIRECTORY)
	file(TO_NATIVE_PATH "${_qt_bin_dir}" _qt_bin_dir)
	# The python module is built into bin/python/lib/pythonX.Y (see python_module).
	if(NOT DEFINED Python_VERSION_MINOR)
		find_package(Python COMPONENTS Interpreter)
	endif()
	set(XSTUDIO_PYTHONVP "python${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}")
	configure_file(run_xstudio.bat.in ${CMAKE_BINARY_DIR}/run_xstudio.bat @ONLY)

elseif(APPLE)

	set_target_properties(${PROJECT_NAME}
		PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/xSTUDIO.app/Contents/MacOS"
		OUTPUT_NAME "${PROJECT_NAME}.bin"
		LINK_DEPENDS_NO_SHARED true
		INSTALL_RPATH "@executable_path/../Frameworks"
		BUILD_RPATH   "@executable_path/../Frameworks"
	)

	add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/xSTUDIO.app/Contents/Resources")

	configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Info.plist" "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
	add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
        ${CMAKE_CURRENT_BINARY_DIR}/Info.plist "${CMAKE_BINARY_DIR}/xSTUDIO.app/Contents/")

	add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
        ${CMAKE_CURRENT_SOURCE_DIR}/xstudio_app.ico "${CMAKE_BINARY_DIR}/xSTUDIO.app/Contents/Resources/")

	# install FFMPEG into the app bundle
	find_program(FFMPEG_APP ffmpeg HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/ffmpeg")
	add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
        ${FFMPEG_APP} "${CMAKE_BINARY_DIR}/xSTUDIO.app/Contents/MacOS/ffmpeg")

    get_target_property(_qmake_executable Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qt_bin_dir "${_qmake_executable}" DIRECTORY)
    find_program(macdeployqt_exe macdeployqt HINTS "${_qt_bin_dir}")
        configure_file(macdeploy.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/macdeploy.cmake @ONLY)
    install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/macdeploy.cmake)

else()

	set_target_properties(${PROJECT_NAME}
		PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
		OUTPUT_NAME "${PROJECT_NAME}.bin"
		LINK_DEPENDS_NO_SHARED true
	)

	install(TARGETS ${PROJECT_NAME}
      RUNTIME DESTINATION bin)

	install(PROGRAMS
	  ${CMAKE_CURRENT_BINARY_DIR}/xstudio.sh
	  DESTINATION bin
	  RENAME xstudio)

	install(PROGRAMS
	  ${CMAKE_CURRENT_SOURCE_DIR}/xstudio_desktop_integration.sh
	  DESTINATION bin
	  RENAME xstudio_desktop_integration)

endif()
