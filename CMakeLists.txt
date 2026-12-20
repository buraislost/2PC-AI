cmake_minimum_required(VERSION 3.25)

# Dependencies come from the deps/ superbuild (no vcpkg); must precede project().
include(cmake/Deps.cmake)

project(CapkfaPlus C CXX CUDA)

# Include custom modules
include(cmake/CompilerOptions.cmake)
include(cmake/Dependencies.cmake)

# OpenVINO configuration
set(OpenVINO_DIR "${CMAKE_SOURCE_DIR}/library/openvino/runtime/cmake")
find_package(OpenVINO CONFIG PATHS "${OpenVINO_DIR}" NO_DEFAULT_PATH)

# Add subdirectories
add_subdirectory(src)
add_subdirectory(examples)
