add_library(SerialCommander STATIC
        Kmbox.h
        Kmbox.cpp
)

target_link_libraries(SerialCommander PUBLIC
        ws2_32
        mswsock
        setupapi
        spdlog::spdlog
        Boost::asio
        Boost::system
)

target_include_directories(SerialCommander PUBLIC
        ${CMAKE_SOURCE_DIR}/src/include
        ${CMAKE_SOURCE_DIR}/src/common
)
