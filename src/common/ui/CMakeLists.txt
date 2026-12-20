add_library(UIFramework STATIC
        theme.h
        theme.cpp
        widgets.h
        widgets.cpp
)

target_link_libraries(UIFramework PUBLIC
        d3d11
        dxgi
        d3dcompiler
        imgui::imgui
        Threads::Threads
)

target_include_directories(UIFramework PUBLIC
        ${CMAKE_SOURCE_DIR}/src/common
)

# Precompiled headers
target_precompile_headers(UIFramework PRIVATE pch.h)
