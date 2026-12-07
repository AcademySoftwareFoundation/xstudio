include(CTest)

SET(LINK_DEPS
	xstudio::data_source
	CAF::core
)

create_tests("${LINK_DEPS}")

# The test source was removed; only configure the target if there is one.
if(TARGET data_source_test)
	target_compile_definitions(data_source_test
		PRIVATE
		RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resource"
	)
endif()
