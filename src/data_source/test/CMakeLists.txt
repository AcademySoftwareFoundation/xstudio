include(CTest)

SET(LINK_DEPS
	xstudio::data_source
	CAF::core
)

create_tests("${LINK_DEPS}")

target_compile_definitions(data_source_test
	PRIVATE
	RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resource"
)
