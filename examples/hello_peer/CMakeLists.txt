cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../components"
    # Vendored libjuice ships as its own self-registering ESP-IDF component
    # (own CMakeLists.txt/Kconfig) rather than being folded into peerlink's
    # SRCS -- see third_party/NOTICE.md. This second entry lets ESP-IDF
    # auto-discover it there; the sibling Monocypher/SHA-256 dirs have no
    # CMakeLists.txt of their own so this scan silently skips them.
    "${CMAKE_CURRENT_LIST_DIR}/../../components/peerlink/third_party")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hello_peer)
