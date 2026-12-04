project(embedded_python VERSION ${XSTUDIO_GLOBAL_VERSION} LANGUAGES CXX)

find_package(Python COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)  # or `add_subdirectory(pybind11)`
find_package(spdlog CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(Imath)

find_package(Python REQUIRED COMPONENTS Interpreter Development)

find_package(PkgConfig REQUIRED)
#pkg_check_modules(LIBB2 REQUIRED IMPORTED_TARGET libb2)

set(SOURCES
	embedded_python.cpp
	embedded_python_actor.cpp
)

add_library(${PROJECT_NAME} SHARED ${SOURCES})
add_library(xstudio::embedded_python ALIAS ${PROJECT_NAME})
default_options(${PROJECT_NAME})

if(UNIX)
	target_compile_options(${PROJECT_NAME}
		PRIVATE -fvisibility=hidden
	)
endif()

target_link_libraries(${PROJECT_NAME}
	PUBLIC
		CAF::core
	PRIVATE
		Imath::Imath
		xstudio::utility
		xstudio::global_store
		xstudio::media
		Python::Python
		#kgConfig::LIBB2
)


set_python_to_proper_build_type()

set_target_properties(${PROJECT_NAME} PROPERTIES LINK_DEPENDS_NO_SHARED true)

if(WIN32)
# Install the entire python install from vcpkg to the bin/python3 folder
install(DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/../../../vcpkg_installed/x64-windows/tools/python3 DESTINATION bin)
endif()