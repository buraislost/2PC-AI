# Dependency bootstrap (replaces the vcpkg toolchain). Include BEFORE project():
# it selects the CUDA compiler and the linker.
#
# All third-party code comes from the deps/ superbuild, installed once into
# BURA_DEPS_DIR/install. The first configure builds it automatically; after
# that a configure only checks a stamp file. Editing anything under deps/
# changes the stamp and triggers an incremental superbuild rebuild.

cmake_host_system_information(RESULT _bura_host_arch QUERY OS_PLATFORM)
if(NOT CMAKE_HOST_WIN32 OR NOT _bura_host_arch MATCHES "AMD64|x86_64")
    message(FATAL_ERROR "Bura builds on Windows x86_64 only.")
endif()

set(_bura_default_deps_dir "${CMAKE_CURRENT_LIST_DIR}/../third_party")
if(DEFINED ENV{BURA_DEPS_DIR})
    set(_bura_default_deps_dir "$ENV{BURA_DEPS_DIR}")
endif()
set(BURA_DEPS_DIR "${_bura_default_deps_dir}" CACHE PATH
    "Dependency workspace: downloads/, build/, install/ (env BURA_DEPS_DIR overrides; share it between clones)")
option(BURA_DEPS_AUTO_BUILD "Build the deps/ superbuild during configure when it is missing or out of date" ON)
cmake_path(ABSOLUTE_PATH BURA_DEPS_DIR NORMALIZE)
set(DEPS_PREFIX "${BURA_DEPS_DIR}/install")

# Stamp = hash of the superbuild definition.
set(_bura_deps_src "${CMAKE_CURRENT_LIST_DIR}/../deps")
cmake_path(ABSOLUTE_PATH _bura_deps_src NORMALIZE)
file(GLOB_RECURSE _bura_deps_inputs "${_bura_deps_src}/*")
list(SORT _bura_deps_inputs)
set(_bura_deps_hash "")
foreach(_f IN LISTS _bura_deps_inputs)
    file(SHA256 "${_f}" _h)
    string(APPEND _bura_deps_hash "${_h}")
endforeach()
string(SHA256 _bura_deps_hash "${_bura_deps_hash}")
string(SUBSTRING "${_bura_deps_hash}" 0 16 _bura_deps_hash)
set(_bura_deps_stamp "${DEPS_PREFIX}/.deps-${_bura_deps_hash}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_bura_deps_inputs})

if(NOT EXISTS "${_bura_deps_stamp}")
    if(NOT BURA_DEPS_AUTO_BUILD)
        message(FATAL_ERROR "Dependencies in ${DEPS_PREFIX} are missing or stale. Build them with:\n"
            "  cmake -S deps -B \"${BURA_DEPS_DIR}/build\" -G Ninja -DDEPS_PREFIX=\"${DEPS_PREFIX}\"\n"
            "  cmake --build \"${BURA_DEPS_DIR}/build\"")
    endif()
    find_program(_bura_cl cl.exe NO_CACHE)
    if(NOT _bura_cl)
        message(FATAL_ERROR "cl.exe is not on PATH. Configure from an x64 Visual Studio developer shell, or run .\\build.ps1.")
    endif()
    if(CMAKE_MAKE_PROGRAM)
        set(_bura_ninja "${CMAKE_MAKE_PROGRAM}")
    else()
        find_program(_bura_ninja ninja NO_CACHE REQUIRED)
    endif()

    # Find the linker next to cl.exe so the deps superbuild does not pick a
    # phantom VS 18 path (CMake 3.31-msvc6 regression).
    get_filename_component(_bura_cl_dir "${_bura_cl}" DIRECTORY)
    find_program(_bura_link link.exe HINTS "${_bura_cl_dir}" NO_DEFAULT_PATH)

    message(STATUS "Building dependencies into ${DEPS_PREFIX} (one-time; logs in ${BURA_DEPS_DIR}/build/ep/Stamp)")
    set(_bura_deps_cmake_args
        "-DCMAKE_MAKE_PROGRAM=${_bura_ninja}"
        "-DDEPS_PREFIX=${DEPS_PREFIX}"
        "-DDEPS_DOWNLOAD_DIR=${BURA_DEPS_DIR}/downloads")
    if(_bura_link)
        list(APPEND _bura_deps_cmake_args "-DCMAKE_LINKER=${_bura_link}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${_bura_deps_src}" -B "${BURA_DEPS_DIR}/build" -G Ninja
                ${_bura_deps_cmake_args}
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${BURA_DEPS_DIR}/build"
        COMMAND_ERROR_IS_FATAL ANY)
    file(GLOB _bura_old_stamps "${DEPS_PREFIX}/.deps-*")
    if(_bura_old_stamps)
        file(REMOVE ${_bura_old_stamps})
    endif()
    file(TOUCH "${_bura_deps_stamp}")
endif()

list(PREPEND CMAKE_PREFIX_PATH "${DEPS_PREFIX}")
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)
set(CMAKE_FIND_USE_PACKAGE_REGISTRY OFF)
set(CMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY OFF)

# CUDA: use the bundled 12.9 redistributable unless a compiler was chosen explicitly.
if(NOT DEFINED CMAKE_CUDA_COMPILER AND NOT DEFINED ENV{CUDACXX} AND EXISTS "${DEPS_PREFIX}/cuda/bin/nvcc.exe")
    set(CMAKE_CUDA_COMPILER "${DEPS_PREFIX}/cuda/bin/nvcc.exe" CACHE FILEPATH "CUDA compiler")
endif()
if(NOT DEFINED CUDAToolkit_ROOT AND CMAKE_CUDA_COMPILER STREQUAL "${DEPS_PREFIX}/cuda/bin/nvcc.exe")
    set(CUDAToolkit_ROOT "${DEPS_PREFIX}/cuda")
endif()

# Linker: lld-link when available (much faster than link.exe).
if(NOT DEFINED CMAKE_LINKER)
    find_program(BURA_LLD_LINK lld-link
        HINTS "$ENV{ProgramFiles}/LLVM/bin" "C:/LLVM/bin"
              "$ENV{VCINSTALLDIR}Tools/Llvm/x64/bin")
    if(BURA_LLD_LINK)
        set(CMAKE_LINKER "${BURA_LLD_LINK}" CACHE FILEPATH "Linker")
    endif()
endif()
