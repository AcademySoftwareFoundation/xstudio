file(GLOB IMAGEFILES ${CMAKE_CURRENT_SOURCE_DIR}/*.*)

add_custom_target(IMAGES ALL)

foreach(IMAGEFile ${IMAGEFILES})
	get_filename_component(IMAGENAME ${IMAGEFile} NAME)
	add_image(${IMAGENAME} ${CMAKE_CURRENT_SOURCE_DIR} IMAGES)
endforeach()