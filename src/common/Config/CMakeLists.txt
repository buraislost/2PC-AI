# Config - application configuration types + JSON file storage
add_library(Config STATIC
    ConfigTypes.h
    ConfigFile.h
    ConfigFile.cpp
)

target_link_libraries(Config PUBLIC
    nlohmann_json::nlohmann_json
)

target_include_directories(Config PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
