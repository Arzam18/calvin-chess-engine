cmake_minimum_required(VERSION 3.22)
project(calvin_native LANGUAGES CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The source archive may keep the original network at its Java resource path,
# or the user may place the same unchanged file directly in this flat native folder.
set(CALVIN_NET_FILE "" CACHE FILEPATH "Path to the original Calvin calvin1024_8b.nnue network")
if(NOT CALVIN_NET_FILE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/calvin1024_8b.nnue")
        set(CALVIN_NET_FILE "${CMAKE_CURRENT_SOURCE_DIR}/calvin1024_8b.nnue")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../src/main/resources/calvin1024_8b.nnue")
        set(CALVIN_NET_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../src/main/resources/calvin1024_8b.nnue")
    endif()
endif()
if(NOT CALVIN_NET_FILE OR NOT EXISTS "${CALVIN_NET_FILE}")
    message(FATAL_ERROR
        "Missing Calvin NNUE file. Supply the original calvin1024_8b.nnue via "
        "-DCALVIN_NET_FILE=/path/to/calvin1024_8b.nnue, or place it in "
        "calvin/ or src/main/resources/. The network is not included in this ZIP.")
endif()
file(SIZE "${CALVIN_NET_FILE}" CALVIN_NET_SIZE)
file(SHA256 "${CALVIN_NET_FILE}" CALVIN_NET_SHA256)
if(NOT CALVIN_NET_SIZE EQUAL 12589120 OR
   NOT CALVIN_NET_SHA256 STREQUAL "85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3")
    message(FATAL_ERROR
        "Wrong Calvin NNUE file. Expected 12,589,120 bytes and SHA-256 "
        "85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3; "
        "got ${CALVIN_NET_SIZE} bytes and SHA-256 ${CALVIN_NET_SHA256}.")
endif()
set(CALVIN_NET_PATH "${CALVIN_NET_FILE}")
configure_file(calvin_embed.S.in "${CMAKE_CURRENT_BINARY_DIR}/calvin_embed.S" @ONLY)

add_executable(calvin calvin.cpp "${CMAKE_CURRENT_BINARY_DIR}/calvin_embed.S")
target_compile_definitions(calvin PRIVATE CALVIN_EMBEDDED_NET=1)
target_compile_options(calvin PRIVATE -O3 -DNDEBUG -fno-rtti)
if(ANDROID)
    target_compile_options(calvin PRIVATE -march=armv8-a+simd -mtune=cortex-a76)
    target_link_options(calvin PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
    set_target_properties(calvin PROPERTIES ANDROID_STL c++_static)
else()
    target_compile_options(calvin PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_test(NAME uci_smoke COMMAND ${CMAKE_COMMAND} -E env sh -c "printf 'uci\\nisready\\nquit\\n' | $<TARGET_FILE:calvin> | grep -q uciok")
endif()
