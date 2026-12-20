# Dear ImGui with the Win32 + DirectX 11 backends, installed as imgui::imgui
# (same layout as the vcpkg port: headers flat in include/).
cmake_minimum_required(VERSION 3.25)
project(imgui CXX)

set(IMGUI_HEADERS
    imgui.h imconfig.h imgui_internal.h imstb_rectpack.h imstb_textedit.h imstb_truetype.h
    backends/imgui_impl_dx11.h backends/imgui_impl_win32.h
    misc/cpp/imgui_stdlib.h
)

add_library(imgui STATIC
    imgui.cpp imgui_demo.cpp imgui_draw.cpp imgui_tables.cpp imgui_widgets.cpp
    backends/imgui_impl_dx11.cpp backends/imgui_impl_win32.cpp
    misc/cpp/imgui_stdlib.cpp
)
target_include_directories(imgui PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/backends>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)

install(TARGETS imgui EXPORT imguiTargets ARCHIVE DESTINATION lib)
install(FILES ${IMGUI_HEADERS} DESTINATION include)
install(EXPORT imguiTargets NAMESPACE imgui:: FILE imguiConfig.cmake DESTINATION share/imgui)
