# Dependency superbuild (replaces vcpkg).
#
# Builds every third-party dependency once, Release-only, static, /MT, into
# DEPS_PREFIX. The main project consumes the result through CMAKE_PREFIX_PATH.
# The main configure step runs this automatically (cmake/Deps.cmake); to run it
# by hand from an x64 VS developer shell:
#
#   cmake -S deps -B third_party/build -G Ninja
#   cmake --build third_party/build
#
# Every download is pinned by SHA256 and cached in DEPS_DOWNLOAD_DIR, so a
# rebuild never re-downloads. Each external build runs in the Ninja console
# pool (one at a time, using every core) while downloads/configures overlap.

cmake_minimum_required(VERSION 3.25)
project(CapkfaDeps NONE)

if(NOT CMAKE_HOST_WIN32 OR NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
    message(FATAL_ERROR "Dependencies are built for Windows x86_64 only.")
endif()

include(ExternalProject)

set(DEPS_PREFIX "${CMAKE_CURRENT_LIST_DIR}/../third_party/install" CACHE PATH "Install prefix for dependencies")
set(DEPS_DOWNLOAD_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/downloads" CACHE PATH "Download cache")
cmake_path(ABSOLUTE_PATH DEPS_PREFIX NORMALIZE)
cmake_path(ABSOLUTE_PATH DEPS_DOWNLOAD_DIR NORMALIZE)

set(TOOLS_DIR "${DEPS_PREFIX}/tools")
set(NASM_EXE "${TOOLS_DIR}/nasm/nasm.exe")
set(CUDA_DIR "${DEPS_PREFIX}/cuda")

set_property(DIRECTORY PROPERTY EP_BASE "${CMAKE_BINARY_DIR}/ep")

# Arguments shared by every CMake-based dependency.
set(DEPS_CMAKE_ARGS
    -G Ninja
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX=${DEPS_PREFIX}
    -DCMAKE_PREFIX_PATH=${DEPS_PREFIX}
    -DCMAKE_FIND_PACKAGE_PREFER_CONFIG=ON
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    -DCMAKE_POLICY_DEFAULT_CMP0091=NEW
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
    -DCMAKE_C_COMPILER=cl
    -DCMAKE_CXX_COMPILER=cl
    -DCMAKE_LINKER=link
    -DCMAKE_CXX_STANDARD=20
    -DCMAKE_CXX_STANDARD_REQUIRED=ON
    -DCMAKE_INSTALL_MESSAGE=NEVER
    -DBUILD_SHARED_LIBS=OFF
    -DBUILD_TESTING=OFF
)
if(CMAKE_MAKE_PROGRAM)
    list(APPEND DEPS_CMAKE_ARGS -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM})
endif()

# Common ExternalProject options: shared download cache, quiet logs that are
# printed on failure, builds serialized in the console pool.
set(DEPS_EP_ARGS
    DOWNLOAD_DIR "${DEPS_DOWNLOAD_DIR}"
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    LOG_DOWNLOAD ON
    LOG_CONFIGURE ON
    LOG_BUILD ON
    LOG_INSTALL ON
    LOG_OUTPUT_ON_FAILURE ON
    USES_TERMINAL_BUILD ON
)

# Prebuilt archive that is only unpacked and copied: dep_unpack(name url sha256 dest)
function(dep_unpack name url sha dest)
    ExternalProject_Add(${name}
        ${DEPS_EP_ARGS}
        URL "${url}"
        URL_HASH SHA256=${sha}
        CONFIGURE_COMMAND ""
        BUILD_COMMAND ""
        INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR> "${dest}"
        ${ARGN}
    )
endfunction()

# ---------------------------------------------------------------- tools
dep_unpack(nasm
    https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/win64/nasm-2.16.03-win64.zip
    3ee4782247bcb874378d02f7eab4e294a84d3d15f3f6ee2de2f47a46aa7226e6
    "${TOOLS_DIR}/nasm")

# ---------------------------------------------------------------- CUDA 12.9 (redistributable, no system install needed)
dep_unpack(cuda_nvcc
    https://developer.download.nvidia.com/compute/cuda/redist/cuda_nvcc/windows-x86_64/cuda_nvcc-windows-x86_64-12.9.86-archive.zip
    227b109663b5e57d2718bcabb24a4ba0d9d4e52d958e327dc476f7c28691be85
    "${CUDA_DIR}")
dep_unpack(cuda_cudart
    https://developer.download.nvidia.com/compute/cuda/redist/cuda_cudart/windows-x86_64/cuda_cudart-windows-x86_64-12.9.79-archive.zip
    179e9c43b0735ffe67207b3da556eb5a0c50f3047961882b7657d3b822d34ef8
    "${CUDA_DIR}"
    DEPENDS cuda_nvcc)
dep_unpack(cuda_cccl
    https://developer.download.nvidia.com/compute/cuda/redist/cuda_cccl/windows-x86_64/cuda_cccl-windows-x86_64-12.9.27-archive.zip
    17aaa7c6b8f94a417d8f3261780b7e34b9cbdfab7513bce86768623b06aa28b5
    "${CUDA_DIR}"
    DEPENDS cuda_cudart)

# ---------------------------------------------------------------- prebuilt binaries
# FFmpeg 7.1.1: shared build (DLLs + import libs), copied next to the exe at build time.
ExternalProject_Add(ffmpeg
    ${DEPS_EP_ARGS}
    URL https://github.com/GyanD/codexffmpeg/releases/download/7.1.1/ffmpeg-7.1.1-full_build-shared.zip
    URL_HASH SHA256=9f28727e8b472a04c1d2e520aaa425dca82721b995139b35710091130ea6e699
    CONFIGURE_COMMAND ""
    BUILD_COMMAND ""
    INSTALL_COMMAND
        ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR>/include "${DEPS_PREFIX}/ffmpeg/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR>/lib "${DEPS_PREFIX}/ffmpeg/lib"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPS_PREFIX}/ffmpeg/bin"
        COMMAND ${CMAKE_COMMAND} -E copy
            <SOURCE_DIR>/bin/avcodec-61.dll <SOURCE_DIR>/bin/avformat-61.dll <SOURCE_DIR>/bin/avutil-59.dll
            <SOURCE_DIR>/bin/swresample-5.dll <SOURCE_DIR>/bin/swscale-8.dll
            "${DEPS_PREFIX}/ffmpeg/bin/"
)

# ---------------------------------------------------------------- small libraries
ExternalProject_Add(nlohmann_json
    ${DEPS_EP_ARGS}
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
    DOWNLOAD_NAME json-3.11.3.tar.xz
    CMAKE_ARGS ${DEPS_CMAKE_ARGS} -DJSON_BuildTests=OFF -DJSON_Install=ON
)
ExternalProject_Add(fmt
    ${DEPS_EP_ARGS}
    URL https://github.com/fmtlib/fmt/releases/download/11.0.2/fmt-11.0.2.zip
    URL_HASH SHA256=40fc58bebcf38c759e11a7bd8fdc163507d2423ef5058bba7f26280c5b9c5465
    CMAKE_ARGS ${DEPS_CMAKE_ARGS} -DFMT_TEST=OFF -DFMT_DOC=OFF -DFMT_INSTALL=ON
)

ExternalProject_Add(spdlog
    ${DEPS_EP_ARGS}
    URL https://github.com/gabime/spdlog/archive/refs/tags/v1.15.2.tar.gz
    URL_HASH SHA256=7a80896357f3e8e920e85e92633b14ba0f229c506e6f978578bdc35ba09e9a5d
    CMAKE_ARGS ${DEPS_CMAKE_ARGS}
        -DSPDLOG_FMT_EXTERNAL=ON -DSPDLOG_BUILD_EXAMPLE=OFF -DSPDLOG_BUILD_TESTS=OFF
        -DSPDLOG_BUILD_BENCH=OFF -DSPDLOG_INSTALL=ON
    DEPENDS fmt
)

ExternalProject_Add(imgui
    ${DEPS_EP_ARGS}
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9.tar.gz
    URL_HASH SHA256=3872a5f90df78fced023c1945f4466b654fd74573370b77b17742149763a7a7c
    PATCH_COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_LIST_DIR}/imgui/CMakeLists.txt" <SOURCE_DIR>/CMakeLists.txt
    CMAKE_ARGS ${DEPS_CMAKE_ARGS}
)

ExternalProject_Add(libjpeg-turbo
    ${DEPS_EP_ARGS}
    URL https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.1.0/libjpeg-turbo-3.1.0.tar.gz
    URL_HASH SHA256=9564c72b1dfd1d6fe6274c5f95a8d989b59854575d4bbee44ade7bc17aa9bc93
    CMAKE_ARGS ${DEPS_CMAKE_ARGS}
        -DCMAKE_ASM_NASM_COMPILER=${NASM_EXE}
        -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_CRT_DLL=OFF
        -DWITH_TURBOJPEG=ON -DWITH_SIMD=ON -DREQUIRE_SIMD=ON -DWITH_TOOLS=OFF -DWITH_TESTS=OFF
    DEPENDS nasm
)

# Boost: header-only Asio (+ System) from the CMake-enabled release tarball.
ExternalProject_Add(boost
    ${DEPS_EP_ARGS}
    URL https://github.com/boostorg/boost/releases/download/boost-1.87.0/boost-1.87.0-cmake.tar.xz
    URL_HASH SHA256=7da75f171837577a52bbf217e17f8ea576c7c246e4594d617bfde7fafd408be5
    CMAKE_ARGS ${DEPS_CMAKE_ARGS}
        "-DBOOST_INCLUDE_LIBRARIES=asio\\;system"
        -DBOOST_ENABLE_MPI=OFF -DBOOST_ENABLE_PYTHON=OFF
        -DBOOST_RUNTIME_LINK=static
        -DBOOST_INSTALL_LAYOUT=system
)

# ---------------------------------------------------------------- OpenCV (core, imgproc, imgcodecs/PNG only)
ExternalProject_Add(opencv
    ${DEPS_EP_ARGS}
    URL https://github.com/opencv/opencv/archive/refs/tags/4.11.0.tar.gz
    URL_HASH SHA256=9a7c11f924eff5f8d8070e297b322ee68b9227e003fd600d4b8122198091665f
    CMAKE_ARGS ${DEPS_CMAKE_ARGS}
        "-DBUILD_LIST=core,imgproc,imgcodecs"
        -DBUILD_WITH_STATIC_CRT=ON -DBUILD_SHARED_LIBS=OFF
        -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_DOCS=OFF
        -DBUILD_opencv_apps=OFF -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF -DBUILD_opencv_js=OFF
        -DOPENCV_GENERATE_PKGCONFIG=OFF -DINSTALL_CREATE_DISTRIB=OFF -DOPENCV_SKIP_PYTHON_LOADER=ON
        -DBUILD_ZLIB=ON -DWITH_PNG=ON -DBUILD_PNG=ON
        -DWITH_JPEG=OFF -DWITH_TIFF=OFF -DWITH_WEBP=OFF -DWITH_OPENJPEG=OFF -DWITH_JASPER=OFF
        -DWITH_OPENEXR=OFF -DWITH_AVIF=OFF -DWITH_IMGCODEC_GIF=OFF
        -DWITH_IPP=OFF -DWITH_ITT=OFF -DWITH_EIGEN=OFF -DWITH_LAPACK=OFF -DWITH_PROTOBUF=OFF
        -DWITH_FLATBUFFERS=OFF -DWITH_ADE=OFF -DWITH_QUIRC=OFF -DWITH_CUDA=OFF -DWITH_OPENVINO=OFF
        -DWITH_FFMPEG=OFF -DWITH_MSMF=OFF -DWITH_DSHOW=OFF -DWITH_GSTREAMER=OFF -DWITH_VTK=OFF
        -DWITH_WIN32UI=OFF -DWITH_OPENCL=ON -DWITH_DIRECTX=ON
        -DOPENCV_ENABLE_NONFREE=OFF -DCV_TRACE=OFF
)
