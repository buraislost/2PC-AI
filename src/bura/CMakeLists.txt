
# Build configuration option
option(ENABLE_CONSOLE "Enable console window for debugging" OFF)

# Define source files
set(BURA_SOURCES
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
    Capture/NDICaptureSource.cpp
    Capture/NDICaptureSource.h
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
    add_executable(Bura ${BURA_SOURCES})
    target_compile_definitions(Bura PRIVATE ENABLE_CONSOLE)
else()
    message(STATUS "Building as GUI application (no console)")
    add_executable(Bura WIN32 ${BURA_SOURCES})
endif()


target_link_libraries(Bura PRIVATE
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
        ${NDI_LIBRARIES}
        ${FFMPEG_LIBRARIES}
        libjpeg-turbo::turbojpeg-static
        windowsapp
        RuntimeObject
)

target_include_directories(Bura PRIVATE
        ${CMAKE_SOURCE_DIR}/src/include
        ${CMAKE_SOURCE_DIR}/src/bura
        ${CMAKE_SOURCE_DIR}/src/bura/Movement/ABCurves/include
        ${OpenCV_INCLUDE_DIRS}
        ${Boost_INCLUDE_DIRS}
        ${ONNX_INCLUDE_DIR}
        ${NDI_INCLUDE_DIR}
        ${FFMPEG_INCLUDE_DIRS}
)

target_link_directories(Bura PRIVATE
    ${FFMPEG_LIBRARY_DIRS}
)

# FFmpeg and the CUDA runtime are linked as DLLs: keep them next to the executable.
add_custom_command(TARGET Bura POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_RUNTIME_DLLS} ${CUDA_RUNTIME_DLLS} "$<TARGET_FILE_DIR:Bura>"
    COMMAND_EXPAND_LISTS
)

set(MEDIUS_DLL "${CMAKE_SOURCE_DIR}/deps/medius/lib/medius_capi.dll")
if(EXISTS "${MEDIUS_DLL}")
    add_custom_command(TARGET Bura POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MEDIUS_DLL}" "$<TARGET_FILE_DIR:Bura>"
    )
else()
    message(WARNING "medius_capi.dll not found at ${MEDIUS_DLL}: Medius mode will not work at runtime")
endif()

set(NDI_DLL "${CMAKE_SOURCE_DIR}/library/NDI/Bin/x64/Processing.NDI.Lib.x64.dll")
if(EXISTS "${NDI_DLL}")
    add_custom_command(TARGET Bura POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NDI_DLL}" "$<TARGET_FILE_DIR:Bura>"
    )
else()
    message(WARNING "Processing.NDI.Lib.x64.dll not found at ${NDI_DLL}: NDI capture will not work at runtime")
endif()

# AB Curves renderer blob: the app resolves it relative to the executable directory.
set(ABC_BLOB "${CMAKE_SOURCE_DIR}/renderer_global_h80.bin")
if(EXISTS "${ABC_BLOB}")
    add_custom_command(TARGET Bura POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ABC_BLOB}" "$<TARGET_FILE_DIR:Bura>"
    )
else()
    message(WARNING "renderer_global_h80.bin not found at ${ABC_BLOB}: AB Curves will not work at runtime")
endif()

# Model files: copy the exported models into <exe>\models, where the app looks for them
# (only changed files are copied). Point BURA_MODELS_DIR elsewhere, or empty to skip.
set(BURA_MODELS_DIR "${CMAKE_SOURCE_DIR}/models/outputs" CACHE PATH "Folder of model files copied next to the executable")
if(BURA_MODELS_DIR AND IS_DIRECTORY "${BURA_MODELS_DIR}")
    add_custom_target(BuraModels ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${BURA_MODELS_DIR}" "$<TARGET_FILE_DIR:Bura>/models"
        COMMENT "Copying models from ${BURA_MODELS_DIR}"
        VERBATIM
    )
    add_dependencies(BuraModels Bura)
endif()

# C++/WinRT coroutine support for WGC capture source
if(MSVC)
    set_source_files_properties(Capture/WGCCaptureSource.cpp PROPERTIES
        COMPILE_FLAGS "/await:strict"
        SKIP_PRECOMPILE_HEADERS ON)
endif()

# Require administrator privileges (needed for GPU clock locking)
if(MSVC)
    set_target_properties(Bura PROPERTIES
        LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\""
    )
endif()

message(STATUS "Bura include dir: ${CMAKE_SOURCE_DIR}/src/include")

# Precompiled headers for faster builds
target_precompile_headers(Bura PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/pch.h>")
