cmake_minimum_required(VERSION 3.22)
project(calvin_native LANGUAGES CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The source archive may keep the original network at its Java resource path,
# or the user may place the same unchanged file directly in this flat native folder.
set(CALVIN_NET_FILE "" CACHE FILEPATH "Path to the updated Calvin calvin1024_16b_hobbes_data.nnue network")
set(CALVIN_ANDROID_CPU_TUNE "generic" CACHE STRING
    "Optional AArch64 CPU scheduling tune; keep generic unless target-device benchmarks justify a specific core")
set(CALVIN_EXPECTED_NET_SHA256 "" CACHE STRING
    "Optional SHA-256 pin for calvin1024_16b_hobbes_data.nnue")
if(NOT CALVIN_NET_FILE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/calvin1024_16b_hobbes_data.nnue")
        set(CALVIN_NET_FILE "${CMAKE_CURRENT_SOURCE_DIR}/calvin1024_16b_hobbes_data.nnue")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../src/main/resources/calvin1024_16b_hobbes_data.nnue")
        set(CALVIN_NET_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../src/main/resources/calvin1024_16b_hobbes_data.nnue")
    endif()
endif()
if(NOT CALVIN_NET_FILE OR NOT EXISTS "${CALVIN_NET_FILE}")
    message(FATAL_ERROR
        "Missing Calvin NNUE file. Supply the original calvin1024_16b_hobbes_data.nnue via "
        "-DCALVIN_NET_FILE=/path/to/calvin1024_16b_hobbes_data.nnue, or place it in "
        "calvin/ or src/main/resources/. The network is not included in this ZIP.")
endif()
file(SIZE "${CALVIN_NET_FILE}" CALVIN_NET_SIZE)
file(SHA256 "${CALVIN_NET_FILE}" CALVIN_NET_SHA256)
# Java serializes 16 * 768 * 1024 input weights, 1024 input biases,
# 2048 output weights and one output bias as little-endian int16 values.
# The checked-in resource is padded to a 64-byte boundary; the loader also
# accepts the exact unpadded Java payload for synthetic/native test fixtures.
math(EXPR CALVIN_NET_PAYLOAD_SIZE "(16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2")
math(EXPR CALVIN_NET_PADDED_SIZE "((${CALVIN_NET_PAYLOAD_SIZE} + 63) / 64) * 64")
if(NOT CALVIN_NET_SIZE EQUAL CALVIN_NET_PAYLOAD_SIZE AND
   NOT CALVIN_NET_SIZE EQUAL CALVIN_NET_PADDED_SIZE)
    message(FATAL_ERROR
        "Wrong Calvin 16-bucket NNUE size. Expected ${CALVIN_NET_PAYLOAD_SIZE} bytes "
        "(payload) or ${CALVIN_NET_PADDED_SIZE} bytes (64-byte padded); "
        "got ${CALVIN_NET_SIZE} bytes. SHA-256: ${CALVIN_NET_SHA256}")
endif()
if(CALVIN_EXPECTED_NET_SHA256 AND
   NOT CALVIN_NET_SHA256 STREQUAL CALVIN_EXPECTED_NET_SHA256)
    message(FATAL_ERROR
        "Calvin NNUE SHA-256 mismatch. Expected ${CALVIN_EXPECTED_NET_SHA256}; got ${CALVIN_NET_SHA256}")
endif()
message(STATUS "Calvin 16-bucket NNUE SHA-256: ${CALVIN_NET_SHA256}")
set(CALVIN_NET_PATH "${CALVIN_NET_FILE}")
configure_file(calvin_embed.S.in "${CMAKE_CURRENT_BINARY_DIR}/calvin_embed.S" @ONLY)

add_executable(calvin calvin.cpp "${CMAKE_CURRENT_BINARY_DIR}/calvin_embed.S")
target_compile_definitions(calvin PRIVATE CALVIN_EMBEDDED_NET=1)
target_compile_options(calvin PRIVATE -O3 -DNDEBUG -fno-rtti)
if(ANDROID)
    target_compile_options(calvin PRIVATE -march=armv8-a+simd "-mtune=${CALVIN_ANDROID_CPU_TUNE}")
    target_link_options(calvin PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
    set_target_properties(calvin PROPERTIES ANDROID_STL c++_static)
else()
    target_compile_options(calvin PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_test(NAME uci_smoke COMMAND ${CMAKE_COMMAND} -E env sh -c "printf 'uci\\nisready\\nquit\\n' | $<TARGET_FILE:calvin> | grep -q uciok")
endif()
