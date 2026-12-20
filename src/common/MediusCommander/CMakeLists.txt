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

    # Copy the runtime DLL next to the executable
    set(MEDIUS_DLL "${MEDIUS_SDK_DIR}/lib/medius_capi.dll")
    if(EXISTS "${MEDIUS_DLL}")
        # Copy to CMAKE_RUNTIME_OUTPUT_DIRECTORY if set, otherwise next to .lib
        add_custom_command(TARGET MediusCommander POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MEDIUS_DLL}"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/medius_capi.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MEDIUS_DLL}"
                "${CMAKE_BINARY_DIR}/medius_capi.dll"
            COMMENT "Copying medius_capi.dll to build output directories"
        )
        # Also copy next to the main executable (if capkfa_plus target exists)
        if(TARGET capkfa_plus)
            add_custom_command(TARGET capkfa_plus POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${MEDIUS_DLL}"
                    "$<TARGET_FILE_DIR:capkfa_plus>/medius_capi.dll"
                COMMENT "Copying medius_capi.dll next to executable"
            )
        endif()
    else()
        message(WARNING "medius_capi.dll not found at ${MEDIUS_DLL} — runtime will fail to load")
    endif()
else()
    message(STATUS "Medius C API not found — MediusDevice will compile as stub")
endif()
