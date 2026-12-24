add_library(MediusCommander STATIC
        MediusDevice.h
        MediusDevice.cpp
)

target_link_libraries(MediusCommander PUBLIC
        spdlog::spdlog
)

target_include_directories(MediusCommander PUBLIC
        ${CMAKE_SOURCE_DIR}/src/include
        ${CMAKE_SOURCE_DIR}/src/common
)

# Medius C API SDK: look in deps/medius/
set(MEDIUS_SDK_DIR "${CMAKE_SOURCE_DIR}/deps/medius")
find_path(MEDIUS_INCLUDE medius.h PATHS "${MEDIUS_SDK_DIR}/include" NO_DEFAULT_PATH)
# Prefer the DLL import lib (medius_capi.dll.lib) over the static lib
set(MEDIUS_DLL_IMPORT_LIB "${MEDIUS_SDK_DIR}/lib/medius_capi.dll.lib")
if(EXISTS "${MEDIUS_DLL_IMPORT_LIB}")
    set(MEDIUS_LIB "${MEDIUS_DLL_IMPORT_LIB}")
else()
    find_library(MEDIUS_LIB medius_capi PATHS "${MEDIUS_SDK_DIR}/lib" NO_DEFAULT_PATH)
endif()

if(MEDIUS_LIB AND MEDIUS_INCLUDE)
    target_link_libraries(MediusCommander PUBLIC ${MEDIUS_LIB})
    target_include_directories(MediusCommander PUBLIC ${MEDIUS_INCLUDE})
    message(STATUS "Medius C API found: ${MEDIUS_LIB}")
else()
    message(STATUS "Medius C API not found — MediusDevice will compile as stub")
endif()
