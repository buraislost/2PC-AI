# C++ standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
    message(FATAL_ERROR "Only x86_64 is supported (CMAKE_SYSTEM_PROCESSOR=${CMAKE_SYSTEM_PROCESSOR}).")
endif()

# Release CRT in every configuration: the prebuilt deps are Release /MT, and a
# single CRT/iterator-debug-level means Debug links against the same libraries.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
# /Z7 instead of /Zi: no mspdbsrv serialization between parallel compiles.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
set(ZIP_PASSWORD "$ENV{BURA_ZIP_PASSWORD}" CACHE STRING "Password of the zip made by copy_to_dist (or set BURA_ZIP_PASSWORD)")

set(CUDNN_INCLUDE_DIR, "library/CUDNN/v9.12/include/13.0")
set(CUDNN_LIBRARIES, "library/CUDNN/v9.12/lib/13.0/x64/cudnn.lib")

add_definitions(-DFMT_ENFORCE_COMPILE_STRING=0)
add_definitions(-DFMT_USE_CONSTEVAL=0)

find_program(SEVEN_ZIP_EXE NAMES 7z 7z.exe PATHS
        "C:/Program Files/7-Zip"
        "C:/Program Files (x86)/7-Zip"
)

function(copy_to_dist target)
    if(NOT SEVEN_ZIP_EXE)
        message(FATAL_ERROR "7z.exe not found. Please install 7-Zip or add it to PATH.")
    endif()
    if(NOT ZIP_PASSWORD)
        message(FATAL_ERROR "copy_to_dist needs a zip password: pass -DZIP_PASSWORD=... or set BURA_ZIP_PASSWORD.")
    endif()
    set(DIST_DIR "${CMAKE_SOURCE_DIR}/dist/${target}")

    add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${DIST_DIR}"
            COMMENT "Creating directory ${DIST_DIR}"
    )

    # Always copy the binary
    add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${target}>" "${DIST_DIR}"
            COMMENT "Copying binary to ${DIST_DIR}"
    )

    foreach(path IN LISTS ARGN)
        if(IS_DIRECTORY "${path}")
            # Copy folder to DIST_DIR/<folder_name>
            get_filename_component(folder_name "${path}" NAME)
            add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E echo "Copying directory ${path} to ${DIST_DIR}/${folder_name}"
                    COMMAND ${CMAKE_COMMAND} -E copy_directory "${path}" "${DIST_DIR}/${folder_name}"
            )
        else()
            # Copy individual file (DLL, etc.)
            add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E echo "Copying file ${path} to ${DIST_DIR}"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${path}" "${DIST_DIR}"
            )
        endif()
    endforeach()

    # Zip the final dist folder
    add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${SEVEN_ZIP_EXE}" a -tzip "${DIST_DIR}.zip" "${DIST_DIR}\\*" -p${ZIP_PASSWORD} -mem=AES256
            COMMENT "Creating password-protected zip at ${DIST_DIR}.zip"
    )
endfunction()
