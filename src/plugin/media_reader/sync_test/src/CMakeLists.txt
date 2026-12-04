find_package(OpenEXR)
find_package(Imath)

SET(LINK_DEPS
	xstudio::media_reader
	OpenEXR::OpenEXR
	Imath::Imath
)

create_plugin_with_alias(media_reader_sync_test xstudio::media_reader::sync_test ${XSTUDIO_GLOBAL_VERSION}  "${LINK_DEPS}")
