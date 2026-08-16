# Host build for peerlink_sim -- see sim/README.md.
#
# Links the *real* production sources from components/peerlink/ (not a
# reimplementation) against the POSIX shim in host_shim/, standing in for
# ESP-IDF (FreeRTOS -> pthreads, NVS -> file-backed stub, plus a handful of
# thin compile-shims -- esp_err/esp_log/mbedtls-entropy/lwip -- documented
# in host_shim/include/). Reuses libjuice's own existing, already-portable
# "Standard CMake Build (Linux, macOS, Windows)" branch unmodified.

cmake_minimum_required(VERSION 3.16)
project(peerlink_sim_harness C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(PEERLINK_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../components/peerlink)

# Pull in libjuice's own portable (non-ESP_PLATFORM) CMake build. NO_TESTS
# skips its unrelated test suite; BUILD_SHARED_LIBS is off since we only
# ever consume the juice-static target (avoids macOS dylib/rpath concerns
# for a plain CLI tool).
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(${PEERLINK_ROOT}/third_party/libjuice ${CMAKE_CURRENT_BINARY_DIR}/libjuice)

# We only ever link juice-static (already EXCLUDE_FROM_ALL); the shared
# "juice" target's own CMakeLists.txt doesn't mark itself excluded, so
# without this it would still build as part of the default "all" target
# for no reason.
set_target_properties(juice PROPERTIES EXCLUDE_FROM_ALL ON)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

add_executable(peerlink_sim
    peerlink_sim/main.c

    host_shim/src/freertos_shim.c
    host_shim/src/nvs_shim.c
    host_shim/src/mbedtls_shim.c
    host_shim/src/esp_shim.c
    host_shim/src/sim_config.c

    ${PEERLINK_ROOT}/src/peerlink.c
    ${PEERLINK_ROOT}/src/peerlink_protocol.c
    ${PEERLINK_ROOT}/src/peerlink_identity.c
    ${PEERLINK_ROOT}/src/peerlink_rs_client.c
    ${PEERLINK_ROOT}/src/peerlink_ice.c
    ${PEERLINK_ROOT}/third_party/monocypher/monocypher.c
    ${PEERLINK_ROOT}/third_party/monocypher-ed25519/monocypher-ed25519.c
    ${PEERLINK_ROOT}/third_party/sha256/sha256.c
)

target_include_directories(peerlink_sim PRIVATE
    host_shim/include
    ${PEERLINK_ROOT}/include
    ${PEERLINK_ROOT}/third_party/monocypher
    ${PEERLINK_ROOT}/third_party/monocypher-ed25519
    ${PEERLINK_ROOT}/third_party/sha256
)

# juice-static propagates its own public include dir + JUICE_STATIC define
# to us automatically via target_link_libraries.
target_link_libraries(peerlink_sim PRIVATE juice-static Threads::Threads)

target_compile_options(peerlink_sim PRIVATE -Wall -Wextra)
