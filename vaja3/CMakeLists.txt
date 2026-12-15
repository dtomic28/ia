cmake_minimum_required(VERSION 3.14)

set(ASSIGNMENT_NAME "vaja3")

if(NOT IA_ROOT_BUILD)
    set(CMAKE_CXX_STANDARD 20)
endif()

project(${ASSIGNMENT_NAME})

# Built on its own (not from the root CMakeLists.txt), so the shared setup has to be done here.
# vaja3 needs no external libraries, so there is nothing to fetch.
if(NOT IA_ROOT_BUILD)
    set_property(GLOBAL PROPERTY USE_FOLDERS ON)

    # Link the MinGW runtime statically, otherwise a different libstdc++-6.dll on PATH can be loaded at runtime.
    # libwinpthread can't be linked statically with this toolchain, so its DLL is copied next to the executables instead.
    if(MINGW)
        add_link_options(-static-libgcc -static-libstdc++)
        get_filename_component(MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(MINGW_RUNTIME_DLLS "${MINGW_BIN_DIR}/libwinpthread-1.dll")
    endif()
endif()

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

if(MINGW_RUNTIME_DLLS)
    file(COPY ${MINGW_RUNTIME_DLLS} DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
endif()

# Example linear programs next to the executables, so the default lprogram.txt is found when run from the build folder
file(GLOB LP_DATA_FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/*.txt)
file(COPY ${LP_DATA_FILES} DESTINATION ${CMAKE_CURRENT_BINARY_DIR})

add_executable(${ASSIGNMENT_NAME}_cli src/cli_main.cpp)
add_executable(${ASSIGNMENT_NAME}_bench src/bench_main.cpp)
add_executable(${ASSIGNMENT_NAME}_stability src/stability_main.cpp)

set_target_properties(
    ${ASSIGNMENT_NAME}_cli
    ${ASSIGNMENT_NAME}_bench
    ${ASSIGNMENT_NAME}_stability
    PROPERTIES FOLDER ${ASSIGNMENT_NAME}
)
