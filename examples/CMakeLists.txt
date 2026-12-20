# Examples directory for capkfa-plus

# Test program for NetCommander
add_executable(test_netcommander test_netcommander.cpp)

# Set C++ standard and compiler options
set_target_properties(test_netcommander PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples"
)

# Include directories
target_include_directories(test_netcommander PRIVATE
    ${CMAKE_SOURCE_DIR}/src/include
    ${CMAKE_SOURCE_DIR}/src/common
)

# Link against NetCommander library
target_link_libraries(test_netcommander PRIVATE
    NetCommander
)