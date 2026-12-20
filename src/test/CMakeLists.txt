add_executable(Test
        main.cpp
)

target_link_libraries(Test PRIVATE
        ${OpenCV_LIBS}
        ObjectDetection
        spdlog::spdlog
)

target_include_directories(Test PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${FFMPEG_INCLUDE_DIRS}
        $<$<BOOL:${NDI_FOUND}>:${NDI_INCLUDE_DIR}>
        ${ONNX_INCLUDE_DIR}
        ${CMAKE_SOURCE_DIR}/src/include
)

target_link_directories(Test PRIVATE ${FFMPEG_LIBRARY_DIRS})

add_custom_command(TARGET Test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CUDA_RUNTIME_DLLS} "$<TARGET_FILE_DIR:Test>"
    COMMAND_EXPAND_LISTS
)

message(STATUS "Test include dir: ${CMAKE_SOURCE_DIR}/src/include")
