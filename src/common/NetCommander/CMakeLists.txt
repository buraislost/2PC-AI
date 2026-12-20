add_library(NetCommander STATIC
        HidTable.h
        kmboxNet.cpp
        kmboxNet.h
        KmBoxDevice.cpp
        KmBoxDevice.h
        SimpleKmBox.h
        SimpleKmBox.cpp
)

target_link_libraries(NetCommander PUBLIC
        ws2_32
        mswsock
        setupapi
        spdlog::spdlog
        Boost::asio
        Boost::system
)

target_include_directories(NetCommander PUBLIC
        ${CMAKE_SOURCE_DIR}/src/include
        ${CMAKE_SOURCE_DIR}/src/common
)
