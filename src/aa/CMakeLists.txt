# bsp-aa: BSPlayer's Android Auto helper.
#
# Builds the aasdk library (https://github.com/opencardev/aasdk) and its
# Android Auto protocol buffers as static libraries, then the bsp-aa program.
# aasdk's own CMake files are written for Debian packaging, so we compile its
# sources directly.  Point AASDK_DIR at an aasdk checkout:
#
#   cmake -S src/aa -B build-aa -DAASDK_DIR=/path/to/aasdk -DBSP_AA_VERSION=1.8.0
#   cmake --build build-aa

cmake_minimum_required(VERSION 3.16)
project(bsp-aa CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(AASDK_DIR "" CACHE PATH "aasdk source checkout")
set(BSP_AA_VERSION "dev" CACHE STRING "version string reported to the phone")
if(NOT EXISTS "${AASDK_DIR}/src" OR NOT EXISTS "${AASDK_DIR}/protobuf/aap_protobuf")
    message(FATAL_ERROR "AASDK_DIR must point at an aasdk checkout (got '${AASDK_DIR}')")
endif()

find_package(Threads REQUIRED)
find_package(Protobuf REQUIRED)
find_package(Boost REQUIRED COMPONENTS system log log_setup)
find_package(OpenSSL REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)

# When cross-compiling (Buildroot), the packages above report the sysroot's
# usr/include as their include directory.  Passed on the command line it comes
# before the C++ headers, and libstdc++'s "#include_next <stdlib.h>" then
# fails.  The compiler searches that directory anyway, so leave it out.
set(BSP_IMPORTED_TARGETS Boost::headers Boost::boost Boost::system Boost::log Boost::log_setup
    Boost::filesystem Boost::thread Boost::regex Boost::chrono Boost::atomic Boost::date_time
    OpenSSL::SSL OpenSSL::Crypto protobuf::libprotobuf PkgConfig::LIBUSB PkgConfig::ALSA)
if(CMAKE_CROSSCOMPILING)
    list(FILTER Protobuf_INCLUDE_DIRS EXCLUDE REGEX "/usr/include/?$")
    foreach(tgt ${BSP_IMPORTED_TARGETS})
        if(TARGET ${tgt})
            get_target_property(aliased ${tgt} ALIASED_TARGET)
            if(aliased)
                set(tgt ${aliased})
            endif()
            get_target_property(dirs ${tgt} INTERFACE_INCLUDE_DIRECTORIES)
            if(dirs)
                list(FILTER dirs EXCLUDE REGEX "/usr/include/?$")
                set_target_properties(${tgt} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${dirs}")
            endif()
        endif()
    endforeach()
endif()

# Protocol buffers.  protoc runs on the build machine; when cross-compiling
# pass -DProtobuf_PROTOC_EXECUTABLE=/path/to/host/protoc.
set(PROTO_ROOT "${AASDK_DIR}/protobuf")
file(GLOB_RECURSE PROTO_FILES "${PROTO_ROOT}/aap_protobuf/*.proto")
set(PROTO_OUT "${CMAKE_CURRENT_BINARY_DIR}/proto")
file(MAKE_DIRECTORY "${PROTO_OUT}")
set(PROTO_SRCS)
foreach(proto ${PROTO_FILES})
    file(RELATIVE_PATH rel "${PROTO_ROOT}" "${proto}")
    string(REGEX REPLACE "\.proto$" "" base "${rel}")
    list(APPEND PROTO_SRCS "${PROTO_OUT}/${base}.pb.cc")
    add_custom_command(
        OUTPUT "${PROTO_OUT}/${base}.pb.cc" "${PROTO_OUT}/${base}.pb.h"
        COMMAND ${Protobuf_PROTOC_EXECUTABLE} --cpp_out=${PROTO_OUT} -I ${PROTO_ROOT} ${proto}
        DEPENDS ${proto}
        VERBATIM)
endforeach()
add_library(aap_protobuf STATIC ${PROTO_SRCS})
target_include_directories(aap_protobuf PUBLIC "${PROTO_OUT}" ${Protobuf_INCLUDE_DIRS})
target_link_libraries(aap_protobuf PUBLIC ${Protobuf_LIBRARIES})
set_target_properties(aap_protobuf PROPERTIES POSITION_INDEPENDENT_CODE ON)

# aasdk itself, without its unit tests.
file(GLOB_RECURSE AASDK_SRCS "${AASDK_DIR}/src/*.cpp")
list(FILTER AASDK_SRCS EXCLUDE REGEX "\.ut\.cpp$")
add_library(aasdk STATIC ${AASDK_SRCS})
target_include_directories(aasdk PUBLIC "${AASDK_DIR}/include")
target_compile_definitions(aasdk PUBLIC BOOST_ALL_DYN_LINK NDEBUG)
target_link_libraries(aasdk PUBLIC aap_protobuf Boost::system Boost::log Boost::log_setup
    OpenSSL::SSL OpenSSL::Crypto PkgConfig::LIBUSB Threads::Threads)

add_executable(bsp-aa bsp-aa.cpp)
target_compile_definitions(bsp-aa PRIVATE BSP_AA_VERSION="${BSP_AA_VERSION}")
target_link_libraries(bsp-aa PRIVATE aasdk PkgConfig::ALSA)
install(TARGETS bsp-aa RUNTIME DESTINATION bin)
