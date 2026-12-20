set(DETECTION_ENGINE_SOURCES
        DetectionEngine.h
        DetectionEngine.cpp
)

add_library(DetectionEngine STATIC ${DETECTION_ENGINE_SOURCES})

target_link_libraries(DetectionEngine PUBLIC
        Config
        Frame
        ObjectDetection
        ${OpenCV_LIBS}
        spdlog::spdlog
)

target_include_directories(DetectionEngine PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src/common
        ${CMAKE_SOURCE_DIR}/src/include
        ${OpenCV_INCLUDE_DIRS}
)

# Precompiled headers
target_precompile_headers(DetectionEngine PRIVATE pch.h)