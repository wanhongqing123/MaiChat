# Standalone consumers get the same session worker as the native hosts.
# Use only the repository's pinned sources and keep them out of embedded builds.
enable_language(C)
get_filename_component(vendor "${CMAKE_CURRENT_LIST_DIR}/../../MaiAgent/third_party" ABSOLUTE)
# Do not silently retain the prior OpenSSL release in an incremental SDK build.
file(SHA256 "${vendor}/openssl/VERSION.dat" version_hash)
string(SUBSTRING "${version_hash}" 0 12 ssl_version)
set(ssl "${CMAKE_CURRENT_BINARY_DIR}/session-openssl-${ssl_version}")
file(MAKE_DIRECTORY "${ssl}")
if(APPLE)
    if(CMAKE_OSX_ARCHITECTURES AND NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
        message(FATAL_ERROR "MaiIM macOS distribution requires arm64")
    endif()
    set(crypto "${ssl}/libcrypto.a")
    set(tls "${ssl}/libssl.a")
    if(NOT EXISTS "${tls}" OR NOT EXISTS "${crypto}")
        execute_process(COMMAND perl "${vendor}/openssl/Configure" darwin64-arm64-cc
            -mmacosx-version-min=11.0 -fPIC no-shared no-tests no-apps no-module
            no-async no-legacy no-comp "--prefix=${ssl}/install"
            WORKING_DIRECTORY "${ssl}" COMMAND_ERROR_IS_FATAL ANY)
        execute_process(COMMAND make -j6 build_generated
            WORKING_DIRECTORY "${ssl}" COMMAND_ERROR_IS_FATAL ANY)
        execute_process(COMMAND make -j6 libcrypto.a libssl.a
            WORKING_DIRECTORY "${ssl}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
elseif(MSVC)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "MaiIM Windows distribution requires x64")
    endif()
    set(crypto "${ssl}/libcrypto.lib")
    set(tls "${ssl}/libssl.lib")
    if(NOT EXISTS "${tls}" OR NOT EXISTS "${crypto}")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env "_CL_=/MD"
            powershell -NoProfile -ExecutionPolicy Bypass -File
            "${vendor}/../scripts/build-openssl-windows.ps1"
            -SourceDir "${vendor}/openssl" -BuildDir "${ssl}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
else()
    message(FATAL_ERROR "Native single-library packaging requires macOS arm64 or Windows x64 (MSVC)")
endif()

# Build the HTTP client for authenticated discovery without host-specific
# optional codecs or other third-party dependencies leaking into the archive.
foreach(flag BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_EXAMPLES BUILD_TESTING CURL_BUILD_TESTING
             BUILD_LIBCURL_DOCS ENABLE_CURL_MANUAL CURL_USE_LIBPSL CURL_USE_LIBSSH2 USE_LIBIDN2
             CURL_USE_SCHANNEL CURL_USE_SECTRANSP USE_NGHTTP2 CURL_BROTLI CURL_ZSTD)
    set(${flag} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(flag BUILD_STATIC_LIBS HTTP_ONLY CURL_DISABLE_INSTALL CURL_USE_OPENSSL)
    set(${flag} ON CACHE BOOL "" FORCE)
endforeach()
set(CURL_ZLIB OFF CACHE STRING "" FORCE)
set(OPENSSL_INCLUDE_DIR "${ssl}/include" CACHE PATH "" FORCE)
set(OPENSSL_CRYPTO_LIBRARY "${crypto}" CACHE FILEPATH "" FORCE)
set(OPENSSL_SSL_LIBRARY "${tls}" CACHE FILEPATH "" FORCE)
# Embed the curl objects directly so a changed curl source relinks MaiIM.
set(SHARE_LIB_OBJECT ON)
add_subdirectory("${vendor}/curl" session-curl EXCLUDE_FROM_ALL)
target_include_directories(libcurl_object PRIVATE "${vendor}/openssl/include")
include("${CMAKE_CURRENT_LIST_DIR}/SessionClient.cmake")
target_link_libraries(MaiIM PRIVATE MaiIM::Sessions)
target_sources(MaiIM PRIVATE "${vendor}/sqlite/sqlite3.c" $<TARGET_OBJECTS:libcurl_object>)
target_include_directories(MaiIM PRIVATE "${vendor}/websocketpp" "${vendor}/asio/asio/include"
    "${vendor}/curl/include" "${ssl}/include" "${vendor}/openssl/include")
target_compile_definitions(MaiIM PRIVATE MAIIM_STANDALONE ASIO_STANDALONE _WEBSOCKETPP_CPP11_STRICT_
    CURL_STATICLIB SQLITE_OMIT_LOAD_EXTENSION)
if(MSVC)
    target_compile_options(MaiIM PRIVATE /bigobj "$<$<COMPILE_LANGUAGE:CXX>:/permissive->")
    target_compile_definitions(MaiIM PRIVATE _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(MaiIM INTERFACE ws2_32 crypt32 advapi32 user32 bcrypt iphlpapi normaliz winmm)
endif()

# target_link_libraries alone does not copy static dependencies into a .a/.lib.
# Re-archive the objects, never an archive inside an archive.
set(merged "$<TARGET_FILE:MaiIM>.merged")
if(APPLE)
    target_link_libraries(MaiIM INTERFACE "-framework CoreFoundation" "-framework SystemConfiguration")
    set(pack /usr/bin/libtool -no_warning_for_no_symbols -static -o "${merged}")
else()
    set(pack "${CMAKE_AR}" /NOLOGO "/OUT:${merged}")
endif()
add_custom_command(TARGET MaiIM POST_BUILD
    COMMAND ${pack} "$<TARGET_FILE:MaiIM>" "${tls}" "${crypto}"
    COMMAND "${CMAKE_COMMAND}" -E rename "${merged}" "$<TARGET_FILE:MaiIM>"
    VERBATIM)
