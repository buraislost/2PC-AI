
# Build configuration option
option(ENABLE_CONSOLE "Enable console window for debugging" OFF)

# Define source files
set(CAPKFA_SOURCES
    main.cpp
    BackgroundManager.cpp
    BackgroundManager.h

    Application.h
    Application.cpp
    ApplicationLayout.cpp
    Components/Overview.h
    Components/Overview.cpp
    Components/ConfigEditor.h
    Components/ConfigEditor.cpp
    Components/Preview.h
    Components/Preview.cpp
    Logic/LogicManager.cpp
    Logic/LogicManager.h
    Movement/KeyWatcher.cpp
    Movement/KeyWatcher.h
    Movement/Km.cpp
    Movement/Km.h
    Capture/CaptureInterface.h
    Capture/CaptureInterface.cpp
    Capture/JpegDecoder.h
    Capture/JpegDecoder.cpp
    Capture/CaptureCardSource.cpp
    Capture/CaptureCardSource.h
    Capture/DXGICaptureSource.cpp
    Capture/DXGICaptureSource.h
    $<$<BOOL:${NDI_FOUND}>:Capture/NDICaptureSource.cpp>
    $<$<BOOL:${NDI_FOUND}>:Capture/NDICaptureSource.h>
    Capture/NetworkCaptureSource.cpp
    Capture/NetworkCaptureSource.h
    Capture/CaptureManager.cpp
    Capture/CaptureManager.h
    Capture/DeviceManager.cpp
    Capture/DeviceManager.h
    Capture/TeleportCaptureSource.cpp
    Capture/TeleportCaptureSource.h
    Capture/WGCCaptureSource.cpp
    Capture/WGCCaptureSource.h
    Movement/ABCurves/ABCurvesRenderer.cpp
    Movement/ABCurves/ABCurvesRenderer.h
    Movement/ABCurves/src/abc_online.c  # C99 sources â€” enable_language(C) below
    Movement/ABCurves/src/abc_fixed.c
    Movement/ABCurves/src/abc_w5_stream.c
    Components/ConfigEditorABCurves.cpp
)

# Create executable with appropriate subsystem
if(ENABLE_CONSOLE)
    message(STATUS "Building with console window enabled")
    add_executable(CapkfaPlus ${CAPKFA_SOURCES})
    target_compile_definitions(CapkfaPlus PRIVATE ENABLE_CONSOLE)
else()
    message(STATUS "Building as GUI application (no console)")
    add_executable(CapkfaPlus WIN32 ${CAPKFA_SOURCES})
endif()


if(NDI_FOUND)
    target_compile_definitions(CapkfaPlus PRIVATE HAS_NDI)
endif()

target_link_libraries(CapkfaPlus PRIVATE
        UIFramework
        Config
        SerialCommander
        MediusCommander
        NetCommander
        ObjectDetection
        Frame
        DetectionEngine
        d3d11
        d3d12
        dxguid.lib
        dxgi
        ws2_32
        mswsock
        ${OpenCV_LIBS}
        Boost::asio
        Boost::system
        spdlog::spdlog
        ${ONNX_LIBRARY}
        $<$<BOOL:${NDI_FOUND}>:${NDI_LIBRARIES}>
        ${FFMPEG_LIBRARIES}
        libjpeg-turbo::turbojpeg-static
        windowsapp
        RuntimeObject
)

target_include_directories(CapkfaPlus PRIVATE
        ${CMAKE_SOURCE_DIR}/src/include
        ${CMAKE_SOURCE_DIR}/src/capkfa_plus
        ${CMAKE_SOURCE_DIR}/src/capkfa_plus/Movement/ABCurves/include
        ${OpenCV_INCLUDE_DIRS}
        ${Boost_INCLUDE_DIRS}
        ${ONNX_INCLUDE_DIR}
        $<$<BOOL:${NDI_FOUND}>:${NDI_INCLUDE_DIR}>
        ${FFMPEG_INCLUDE_DIRS}
)

target_link_directories(CapkfaPlus PRIVATE
    ${FFMPEG_LIBRARY_DIRS}
)

# FFmpeg and the CUDA runtime are linked as DLLs: keep them next to the executable.
add_custom_command(TARGET CapkfaPlus POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_RUNTIME_DLLS} ${CUDA_RUNTIME_DLLS} "$<TARGET_FILE_DIR:CapkfaPlus>"
    COMMAND_EXPAND_LISTS
)

# Model files: copy the exported models into <exe>\models, where the app looks for them
# (only changed files are copied). Point CAPKFA_MODELS_DIR elsewhere, or empty to skip.
set(CAPKFA_MODELS_DIR "${CMAKE_SOURCE_DIR}/models/outputs" CACHE PATH "Folder of model files copied next to the executable")
if(CAPKFA_MODELS_DIR AND IS_DIRECTORY "${CAPKFA_MODELS_DIR}")
    add_custom_target(CapkfaPlusModels ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${CAPKFA_MODELS_DIR}" "$<TARGET_FILE_DIR:CapkfaPlus>/models"
        COMMENT "Copying models from ${CAPKFA_MODELS_DIR}"
        VERBATIM
    )
    add_dependencies(CapkfaPlusModels CapkfaPlus)
endif()

# C++/WinRT coroutine support for WGC capture source
if(MSVC)
    set_source_files_properties(Capture/WGCCaptureSource.cpp PROPERTIES
        COMPILE_FLAGS "/await:strict"
        SKIP_PRECOMPILE_HEADERS ON)
endif()

# Require administrator privileges (needed for GPU clock locking)
if(MSVC)
    set_target_properties(CapkfaPlus PROPERTIES
        LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\""
    )
endif()

message(STATUS "CapkfaPlus include dir: ${CMAKE_SOURCE_DIR}/src/include")

# Precompiled headers for faster builds
target_precompile_headers(CapkfaPlus PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/pch.h>")
