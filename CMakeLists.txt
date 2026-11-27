cmake_minimum_required(VERSION 3.14)

# macOS: std::format (used all over the engine) needs a recent libc++, so target a recent macOS.
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS version" FORCE)
endif()

# CMake 4.x dropped support for projects declaring cmake_minimum_required < 3.5, the bundled third-party libs (rttr, ...) do.
if(NOT CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
endif()

project(dark)

# Objective-C must be enabled at the top level so glfw (Cocoa) and nativefiledialog both get a compiler.
if(APPLE)
    enable_language(OBJC)
endif()
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED on)

set(LIBRARY_OUTPUT_PATH    ${CMAKE_BINARY_DIR})
set(EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR})


SET(GLFW_INSTALL                   OFF CACHE BOOL "" FORCE) 
SET(GLFW_BUILD_DOCS                OFF CACHE BOOL "" FORCE) 
SET(GLFW_BUILD_TESTS               OFF CACHE BOOL "" FORCE) 
SET(GLFW_BUILD_EXAMPLES            OFF CACHE BOOL "" FORCE)  
add_subdirectory("${PROJECT_SOURCE_DIR}/external/glfw")

SET(BUILD_RTTR_DYNAMIC             OFF CACHE BOOL "" FORCE) 
SET(BUILD_UNIT_TESTS               OFF CACHE BOOL "" FORCE) 
SET(BUILD_STATIC                   ON  CACHE BOOL "" FORCE) 
SET(BUILD_WITH_STATIC_RUNTIME_LIBS OFF CACHE BOOL "" FORCE) 
SET(BUILD_WITH_RTTI                ON  CACHE BOOL "" FORCE) 
SET(BUILD_BENCHMARKS               OFF CACHE BOOL "" FORCE) 
SET(BUILD_EXAMPLES                 OFF CACHE BOOL "" FORCE) 
SET(BUILD_DOCUMENTATION            OFF CACHE BOOL "" FORCE) 
SET(BUILD_INSTALLER                OFF CACHE BOOL "" FORCE) 
SET(BUILD_PACKAGE                  OFF CACHE BOOL "" FORCE) 
SET(USE_PCH                        ON  CACHE BOOL "" FORCE) 
SET(CUSTOM_DOXYGEN_STYLE           OFF CACHE BOOL "" FORCE) 
SET(BUILD_WEBSITE_DOCU             OFF CACHE BOOL "" FORCE) 
add_subdirectory("${PROJECT_SOURCE_DIR}/external/rttr")

add_subdirectory("${PROJECT_SOURCE_DIR}/external/assimp")
add_subdirectory("${PROJECT_SOURCE_DIR}/external/nativefiledialogs")
add_subdirectory("${PROJECT_SOURCE_DIR}/external/lz4/cmake") 

file(GLOB_RECURSE shaderHeaders CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/install/shader/*.h")

file(GLOB_RECURSE engineHeaders CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/source/engine/*.h")
file(GLOB_RECURSE engineSource CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/source/engine/*.cpp")

file(GLOB_RECURSE editorHeaders CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/source/editor/*.h")
file(GLOB_RECURSE editorSource CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/source/editor/*.cpp")

add_executable(dark ${editorSource} ${editorHeaders} ${engineSource} ${engineHeaders} ${shaderHeaders})

find_package(Vulkan REQUIRED)

source_group(TREE "${PROJECT_SOURCE_DIR}/source/engine" PREFIX "engine" FILES ${engineSource} ${engineHeaders}) 
source_group(TREE "${PROJECT_SOURCE_DIR}/source/editor" PREFIX "editor" FILES ${editorSource} ${editorHeaders}) 
source_group(TREE "${PROJECT_SOURCE_DIR}/install/shader" PREFIX "shader" FILES ${shaderHeaders}) 

target_precompile_headers(dark PRIVATE 
    "${PROJECT_SOURCE_DIR}/source/engine/utils/utils.h" 
)

if(APPLE)
    # Vulkan on macOS goes through the Vulkan loader + MoltenVK ICD from the LunarG Vulkan SDK (https://vulkan.lunarg.com).
    # Source <sdk>/setup-env.sh (or use run_macos.sh) so VULKAN_SDK / VK_ICD_FILENAMES are set.
    message(STATUS "Vulkan: ${Vulkan_LIBRARY}  glslc: ${Vulkan_GLSLC_EXECUTABLE}")
endif()

# Visual studio incremental build.
if(MSVC)
    target_compile_options(dark PUBLIC "/ZI")
    target_link_options(dark PUBLIC "/INCREMENTAL")   
endif()  

# Big obj flag.
if(MSVC)
    target_compile_options(dark PRIVATE /bigobj)
elseif(MINGW)
    target_compile_options(dark PRIVATE -Wa,-mbig-obj)
endif()

# Apple clang: the engine uses MSVC style pragmas which clang just ignores.
if(APPLE)
    target_compile_options(dark PRIVATE -Wno-unknown-pragmas)
endif()

target_link_libraries(dark PUBLIC glfw Vulkan::Vulkan nativefiledialog RTTR::Core_Lib lz4_static assimp)

target_include_directories(dark PUBLIC 
    "${PROJECT_SOURCE_DIR}/external/include" 
    "${PROJECT_SOURCE_DIR}/source" 
    "${PROJECT_SOURCE_DIR}/install/shader" 
    "${PROJECT_SOURCE_DIR}/source/engine"
    "${PROJECT_SOURCE_DIR}/external/tracy")

set_target_properties(dark PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/install")

# The engine loads config/shader/font/... relative to the install folder, so run from there.
add_custom_target(run
    COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_SOURCE_DIR}/install" $<TARGET_FILE:dark>
    DEPENDS dark
    USES_TERMINAL) 