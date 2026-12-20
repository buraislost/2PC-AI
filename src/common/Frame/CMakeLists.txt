set(FRAME_SOURCES
        Frame.h
        FrameSlot.h
        FrameSlot.cpp
        OverlaySlot.h
        DetectionSlot.h
)

add_library(Frame INTERFACE)

target_sources(Frame INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/Frame.h
        ${CMAKE_CURRENT_SOURCE_DIR}/FrameSlot.h
        ${CMAKE_CURRENT_SOURCE_DIR}/FrameSlot.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/OverlaySlot.h
        ${CMAKE_CURRENT_SOURCE_DIR}/DetectionSlot.h
)

target_include_directories(Frame INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${OpenCV_INCLUDE_DIRS}
)