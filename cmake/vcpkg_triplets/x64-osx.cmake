set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

set(VCPKG_CMAKE_SYSTEM_NAME Darwin)
set(VCPKG_OSX_ARCHITECTURES x86_64)

# OpenSSL's x86_64 assembly registers OPENSSL_cpuid_setup as a static initializer that
# Apple's linker cannot resolve when static libcrypto is linked into a dylib ("fixup error
# (kind=imageOffset32) ... target '_OPENSSL_cpuid_setup' does not have address").
# The port already builds no-asm for universal macOS builds.
if(PORT STREQUAL "openssl")
    set(VCPKG_CONFIGURE_MAKE_OPTIONS no-asm)
endif()

# Dynamic libs are preferred, and some cases necessary,
# but VCPKG will not build python3 and its dependencies
# as dynamic libs
if(NOT PORT MATCHES ".*bzip2.*" 
    AND NOT PORT MATCHES ".*expat.*" 
    AND NOT PORT MATCHES ".*gettext.*" 
    AND NOT PORT MATCHES ".*ffi.*" 
    AND NOT PORT MATCHES ".*iconv.*" 
    AND NOT PORT MATCHES ".*zma.*" 
    AND NOT PORT MATCHES ".*openssl.*" 
    AND NOT PORT MATCHES ".*sqlite.*" 
    AND NOT PORT MATCHES ".*zlib.*")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
    message("PORT DYNAMIC " ${PORT})
else()
    message("PORT STATIC " ${PORT})
endif()
