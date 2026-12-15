cmake_minimum_required(VERSION 3.14)

set(ASSIGNMENT_NAME "vaja2")

if(NOT IA_ROOT_BUILD)
    set(CMAKE_CXX_STANDARD 20)
endif()

project(${ASSIGNMENT_NAME})

include(FetchContent)

# Built on its own (not from the root CMakeLists.txt), so the shared setup has to be done here
if(NOT IA_ROOT_BUILD)
    set_property(GLOBAL PROPERTY USE_FOLDERS ON)

    # Link the MinGW runtime statically, otherwise a different libstdc++-6.dll on PATH can be loaded at runtime.
    # libwinpthread can't be linked statically with this toolchain, so its DLL is copied next to the executables instead.
    if(MINGW)
        add_link_options(-static-libgcc -static-libstdc++)
        get_filename_component(MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(MINGW_RUNTIME_DLLS "${MINGW_BIN_DIR}/libwinpthread-1.dll")
    endif()

    # Boost.Multiprecision (cpp_int) in standalone mode, so the rest of Boost isn't needed.
    # Standalone mode still requires the header-only Boost.Config.
    FetchContent_Declare(boost_config
        GIT_REPOSITORY https://github.com/boostorg/config.git
        GIT_TAG        boost-1.92.0
        GIT_SHALLOW    TRUE
    )
    FetchContent_Declare(boost_multiprecision
        GIT_REPOSITORY https://github.com/boostorg/multiprecision.git
        GIT_TAG        boost-1.92.0
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(boost_config boost_multiprecision)
    target_link_libraries(boost_multiprecision INTERFACE Boost::config)

    # Linked to every target added after this point
    link_libraries(Boost::multiprecision)
endif()

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

if(MINGW_RUNTIME_DLLS)
    file(COPY ${MINGW_RUNTIME_DLLS} DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
endif()

add_executable(${ASSIGNMENT_NAME}_share_bench src/share_bench_main.cpp)
add_executable(${ASSIGNMENT_NAME}_naive_test src/naive_test_main.cpp)

# GUI libraries, already there when vaja1 is part of the same build
if(NOT TARGET imgui)
    set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
    set(NFD_BUILD_TESTS     OFF CACHE BOOL "" FORCE)
    set(NFD_INSTALL         OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4
        GIT_SHALLOW    TRUE
    )
    FetchContent_Declare(imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        v1.92.9b
        GIT_SHALLOW    TRUE
    )
    FetchContent_Declare(implot
        GIT_REPOSITORY https://github.com/epezent/implot.git
        GIT_TAG        v1.0
        GIT_SHALLOW    TRUE
    )
    # Native "Open file" / "Save file" / "Pick folder" dialogs, ImGui has none of its own
    FetchContent_Declare(nfd
        GIT_REPOSITORY https://github.com/btzy/nativefiledialog-extended.git
        GIT_TAG        v1.4.1
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(glfw imgui implot nfd)

    find_package(OpenGL REQUIRED)

    # ImGui and ImPlot ship without CMake support, so build them as a static library here
    add_library(imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
        ${implot_SOURCE_DIR}/implot.cpp
        ${implot_SOURCE_DIR}/implot_items.cpp
    )
    target_include_directories(imgui PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
        ${implot_SOURCE_DIR}
    )
    target_link_libraries(imgui PUBLIC glfw OpenGL::GL)
    set_target_properties(imgui nfd PROPERTIES FOLDER ${ASSIGNMENT_NAME})
endif()

add_executable(${ASSIGNMENT_NAME}_gui src/gui_main.cpp)
target_link_libraries(${ASSIGNMENT_NAME}_gui PRIVATE imgui nfd)

set_target_properties(
    ${ASSIGNMENT_NAME}_share_bench
    ${ASSIGNMENT_NAME}_naive_test
    ${ASSIGNMENT_NAME}_gui
    PROPERTIES FOLDER ${ASSIGNMENT_NAME}
)
