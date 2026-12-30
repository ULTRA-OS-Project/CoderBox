# Apps/IDE/CMakeLists.txt
# ULTRA IDE - CMake Build Configuration
# Version: 1.0.0
# Last Modified: 2025-12-28
# Author: UltraCanvas Framework / ULTRA IDE

cmake_minimum_required(VERSION 3.16)

# ============================================================================
# PROJECT DEFINITION
# ============================================================================

project(CoderBox
    VERSION 1.0.0
    DESCRIPTION "CoderBox - Integrated Development Environment for ULTRA OS"
    LANGUAGES CXX
)

# ============================================================================
# BUILD OPTIONS
# ============================================================================

option(CODERBOX_BUILD_TESTS      "Build unit tests"                    OFF)
# OFF: only the tests of the build code (Build/, the plugins, the project
# file), which need no UltraCanvas - a compiler and CMake are enough (CI's
# Visual C++ leg; UltraCanvas itself builds with MinGW / Clang on Windows)
option(CODERBOX_BUILD_APP        "Build CoderBox itself (needs UltraCanvas)" ON)
option(CODERBOX_BUILD_DOCS       "Build documentation"                 OFF)
option(CODERBOX_ENABLE_SANITIZERS "Enable address/undefined sanitizers" OFF)
option(CODERBOX_USE_SYSTEM_JSON  "Use system-installed JSON library"   OFF)

# Compiler plugin options - enable/disable specific plugins
option(CODERBOX_PLUGIN_GCC       "Build GCC/G++ compiler plugin"       ON)
option(CODERBOX_PLUGIN_FREEPASCAL "Build FreePascal compiler plugin"   ON)
option(CODERBOX_PLUGIN_RUST      "Build Rust/Cargo compiler plugin"    ON)
option(CODERBOX_PLUGIN_PYTHON    "Build Python compiler plugin"        ON)
option(CODERBOX_PLUGIN_JAVA      "Build Java compiler plugin"          ON)
option(CODERBOX_PLUGIN_GO        "Build Go compiler plugin"            ON)
option(CODERBOX_PLUGIN_CSHARP    "Build C# compiler plugin"            ON)
option(CODERBOX_PLUGIN_FORTRAN   "Build Fortran compiler plugin"       ON)
option(CODERBOX_PLUGIN_LUA       "Build Lua compiler plugin"           ON)

# ============================================================================
# C++ STANDARD AND COMPILER SETTINGS
# ============================================================================

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# Export compile commands for IDE integration
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Position independent code (required for shared libraries)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ============================================================================
# COMPILER FLAGS
# ============================================================================

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # Common flags for GCC and Clang
    add_compile_options(
        -Wall
        -Wextra
        -Wpedantic
        -Wno-unused-parameter
        -Wno-missing-field-initializers
    )
    
    # Debug flags
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_compile_options(-g -O0)
        add_compile_definitions(DEBUG _DEBUG CODERBOX_DEBUG=1)
    endif()
    
    # Release flags
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        add_compile_options(-O3 -DNDEBUG)
    endif()
    
    # RelWithDebInfo flags
    if(CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
        add_compile_options(-O2 -g -DNDEBUG)
    endif()
    
    # Sanitizers
    if(CODERBOX_ENABLE_SANITIZERS)
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
    
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # MSVC flags
    add_compile_options(
        /W4
        /permissive-
        /Zc:__cplusplus
        /utf-8
    )
    
    # Debug flags
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_compile_options(/Od /Zi)
        add_compile_definitions(DEBUG _DEBUG CODERBOX_DEBUG=1)
    endif()
    
    # Release flags
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        add_compile_options(/O2 /DNDEBUG)
    endif()
endif()

# ============================================================================
# FIND DEPENDENCIES
# ============================================================================

# Threading support
find_package(Threads REQUIRED)

if(CODERBOX_BUILD_APP)
# fmt (in UltraCanvas's public interface) is UltraCanvas's to choose: an
# installed fmt, or the revision it pins and fetches. CoderBox fetched its own
# 10.2.1 here, which then won for UltraCanvas too - and does not build with
# the Clang MSYS2 ships (CLANG64: its format strings are not constant
# expressions).

# UltraCanvas — built from source so edits in UltraCanvas/ trigger a rebuild.
# Point at the inner library CMakeLists, not the outer demo-app project root.
# Custom binary dir is required because the source path is a symlink outside
# CoderBox's tree (CoderBox/UltraCanvas -> /home/slenz/projects/UltraCanvas).
#
# The library directory decides its own platform backends
# (ULTRACANVAS_HAS_NATIVE_*: the trash Project > Remove File uses, folder
# watching, ...) - cmake/UltraCanvasPlatformFeatures.cmake in UltraCanvas.
# An UltraCanvas older than that module decides them only in its top-level
# CMakeLists, which adding this directory skips: the trash is set here then.
if(NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/UltraCanvas/cmake/UltraCanvasPlatformFeatures.cmake
   AND NOT IOS AND (WIN32 OR APPLE OR (UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)))
    set(ULTRACANVAS_HAS_NATIVE_TRASH ON)
endif()
if(NOT TARGET UltraCanvas)
    add_subdirectory(
        ${CMAKE_CURRENT_LIST_DIR}/UltraCanvas/UltraCanvas
        ${CMAKE_BINARY_DIR}/UltraCanvas_build
    )
endif()

# Platform-specific extras CoderBox itself needs (UltraCanvas already pulls
# in cairo, pango, freetype, glib, tinyxml2, vips, gtk3, x11, fontconfig, fmt).
if(APPLE)
    find_library(COCOA_LIBRARY Cocoa)
    find_library(COREGRAPHICS_LIBRARY CoreGraphics)
endif()
endif() # CODERBOX_BUILD_APP

# ============================================================================
# SOURCE FILES
# ============================================================================

# Core IDE sources
set(CODERBOX_CORE_SOURCES
    UI/UCCoderBox_Core.cpp
    UI/UCCoderBox_Commands.cpp
    UI/UCCoderBox_Tools.cpp
    UI/UltraCanvasSearchBar.cpp
    UI/UCCoderBoxTextArea.cpp
    UI/UCConfigDialog.cpp
    UI/UCNewProjectDialog.cpp
    UI/UCProjectPropertiesDialog.cpp
    CoderBox.cpp
    main.cpp
)

set(CODERBOX_CORE_HEADERS
    CoderBox.h
    UI/UCCoderBox_Core.h
    UI/UltraCanvasSearchBar.h
    UI/UCCoderBoxTextArea.h
    UI/UCCoderBoxTheme.h
    UI/UCConfigDialog.h
    UI/UCNewProjectDialog.h
    UI/UCProjectPropertiesDialog.h
)

# Project management sources
set(CODERBOX_PROJECT_SOURCES
    Project/UCCoderBoxProject.cpp
    Project/UCCoderBoxProjectTreeView.cpp
)

set(CODERBOX_PROJECT_HEADERS
    Project/UCCoderBoxProject.h
    Project/UCCoderBoxProjectTreeView.h
)

# Build system sources
set(CODERBOX_BUILD_SOURCES
    Build/UCBuildManager.cpp
    Build/UCPipedProcess.cpp
    Build/UCBuildOutput.cpp
    Build/UCCMakeParser.cpp
)

set(CODERBOX_BUILD_HEADERS
    Build/IUCCompilerPlugin.h
    Build/UCBuildManager.h
    Build/UCBuildOutput.h
    Build/UCCMakeParser.h
    Build/UCPathUtf8.h
    Build/UCProcess.h
)

# Compiler plugin sources - conditionally included
set(CODERBOX_PLUGIN_SOURCES "")
set(CODERBOX_PLUGIN_HEADERS "")

if(CODERBOX_PLUGIN_GCC)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCGCCPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCGCCPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_GCC_ENABLED)
endif()

if(CODERBOX_PLUGIN_FREEPASCAL)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCFreePascalPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCFreePascalPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_FREEPASCAL_ENABLED)
endif()

if(CODERBOX_PLUGIN_RUST)
    list(APPEND CODERBOX_PLUGIN_SOURCES 
        Build/Plugins/UCRustPlugin.cpp
        Build/Plugins/UCRustPlugin_Cargo.cpp
    )
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCRustPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_RUST_ENABLED)
endif()

if(CODERBOX_PLUGIN_PYTHON)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCPythonPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCPythonPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_PYTHON_ENABLED)
endif()

if(CODERBOX_PLUGIN_JAVA)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCJavaPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCJavaPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_JAVA_ENABLED)
endif()

if(CODERBOX_PLUGIN_GO)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCGoPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCGoPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_GO_ENABLED)
endif()

if(CODERBOX_PLUGIN_CSHARP)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCCSharpPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCCSharpPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_CSHARP_ENABLED)
endif()

if(CODERBOX_PLUGIN_FORTRAN)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCFortranPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCFortranPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_FORTRAN_ENABLED)
endif()

if(CODERBOX_PLUGIN_LUA)
    list(APPEND CODERBOX_PLUGIN_SOURCES Build/Plugins/UCLuaPlugin.cpp)
    list(APPEND CODERBOX_PLUGIN_HEADERS Build/Plugins/UCLuaPlugin.h)
    add_compile_definitions(CODERBOX_PLUGIN_LUA_ENABLED)
endif()

# CMake integration sources (optional future)
set(CODERBOX_CMAKE_SOURCES
    # Build/CMakeIntegration/UCCMakeParser.cpp
)

set(CODERBOX_CMAKE_HEADERS
    # Build/CMakeIntegration/UCCMakeParser.h
)

# UI sources (Phase 4 - future)
set(CODERBOX_UI_SOURCES
    # UI/UCIDELayout.cpp
    # UI/UCIDEMenuBar.cpp
    # UI/UCIDEToolbar.cpp
    # UI/UCIDEStatusBar.cpp
    # UI/UCIDEOutputConsole.cpp
)

set(CODERBOX_UI_HEADERS
    # UI/UCIDELayout.h
    # UI/UCIDEMenuBar.h
    # UI/UCIDEToolbar.h
    # UI/UCIDEStatusBar.h
    # UI/UCIDEOutputConsole.h
)

# Editor sources (Phase 4 - future)
set(CODERBOX_EDITOR_SOURCES
    # Editor/UCIDEEditor.cpp
)

set(CODERBOX_EDITOR_HEADERS
    # Editor/UCIDEEditor.h
)

# Debugger subsystem: gdb, LLDB and a Debug Adapter Protocol program
# (File > Configuration > Debugger). The rest of the Debug/ tree (the DAP
# server, the disassembly and memory views) is not built.
option(CODERBOX_ENABLE_DEBUGGER "Build the debugger subsystem" ON)
set(CODERBOX_DEBUG_SOURCES "")
set(CODERBOX_DEBUG_HEADERS "")
if(CODERBOX_ENABLE_DEBUGGER)
    list(APPEND CODERBOX_DEBUG_SOURCES
        Debug/Core/UCDebugManager.cpp
        Debug/Breakpoints/UCBreakpointManager.cpp
        Debug/Breakpoints/UCWatchManager.cpp
        Debug/GDB/UCGDBProcess.cpp
        Debug/GDB/UCGDBMIParser.cpp
        Debug/GDB/UCGDBPlugin.cpp
        Debug/GDB/UCGDBPluginCommands.cpp
        Debug/GDB/UCGDBPluginInspection.cpp
        Debug/Breakpoints/UCLLDBPlugin.cpp
        Debug/DAP/UCDAPClient.cpp
        Debug/DAP/UCDAPTypes.cpp
        Debug/DAP/UCDAPDebuggerPlugin.cpp
        Debug/Testing/UCTestTypes.cpp
        Debug/Testing/UCTestDebugger.cpp
        Debug/Testing/UCGoogleTestAdapter.cpp
        Debug/Testing/UCCatch2Adapter.cpp
        UI/UCDebugView.cpp
    )
    list(APPEND CODERBOX_DEBUG_HEADERS
        Debug/Core/IUCDebuggerPlugin.h
        Debug/Core/UCDebuggerPluginRegistry.h
        Debug/Core/UCDebugManager.h
        Debug/Breakpoints/UCBreakpointManager.h
        Debug/Breakpoints/UCWatchManager.h
        Debug/GDB/UCGDBPlugin.h
        Debug/GDB/UCGDBProcess.h
        Debug/GDB/UCGDBMIParser.h
        Debug/Types/UCDebugEnums.h
        Debug/Types/UCDebugStructs.h
        Debug/Types/UCDebugForward.h
        Debug/Stack/UCStackFrame.h
        UI/UCDebugView.h
    )
    add_compile_definitions(CODERBOX_DEBUGGER_ENABLED)
endif()

# ============================================================================
# COMBINE ALL SOURCES
# ============================================================================

set(CODERBOX_ALL_SOURCES
    ${CODERBOX_CORE_SOURCES}
    ${CODERBOX_PROJECT_SOURCES}
    ${CODERBOX_BUILD_SOURCES}
    ${CODERBOX_PLUGIN_SOURCES}
    ${CODERBOX_CMAKE_SOURCES}
    ${CODERBOX_UI_SOURCES}
    ${CODERBOX_EDITOR_SOURCES}
    ${CODERBOX_DEBUG_SOURCES}
)

set(CODERBOX_ALL_HEADERS
    ${CODERBOX_CORE_HEADERS}
    ${CODERBOX_PROJECT_HEADERS}
    ${CODERBOX_BUILD_HEADERS}
    ${CODERBOX_PLUGIN_HEADERS}
    ${CODERBOX_CMAKE_HEADERS}
    ${CODERBOX_UI_HEADERS}
    ${CODERBOX_EDITOR_HEADERS}
    ${CODERBOX_DEBUG_HEADERS}
)

# ============================================================================
# BUILD TARGETS
# ============================================================================

if(CODERBOX_BUILD_APP)
# Main executable
add_executable(CoderBox
    ${CODERBOX_ALL_SOURCES}
    ${CODERBOX_ALL_HEADERS}
)

# Undo / Redo's history menu needs the text area's named undo steps
# (UltraCanvasTextArea::GetUndoSteps); with an UltraCanvas older than them the
# toolbar's buttons have no right-click menu.
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/UltraCanvas/UltraCanvas/include/UltraCanvasTextArea.h
     _coderbox_undo_steps REGEX "GetUndoSteps")
if(_coderbox_undo_steps)
    target_compile_definitions(CoderBox PRIVATE CODERBOX_HAS_UNDO_STEPS)
endif()

# Include directories (CoderBox's own headers; UltraCanvas include path is
# propagated via the UltraCanvas target's PUBLIC interface).
target_include_directories(CoderBox PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    # nlohmann/json, which the DAP client reads its messages with
    ${CMAKE_CURRENT_SOURCE_DIR}/UltraCanvas/UltraCanvas/third_party
)

# ============================================================================
# LINK LIBRARIES
# ============================================================================

# UltraCanvas transitively brings in cairo, pango, freetype, glib, tinyxml2,
# libvips, gtk3, x11, fontconfig, fmt, and platform GL libs.
target_link_libraries(CoderBox PRIVATE
    UltraCanvas
    Threads::Threads
)

# Platform-specific libraries
if(UNIX AND NOT APPLE)
    target_link_libraries(CoderBox PRIVATE dl)

elseif(WIN32)
    target_link_libraries(CoderBox PRIVATE
        user32
        gdi32
        shell32
        ole32
        comdlg32
        advapi32
        ws2_32      # the DAP client's socket
    )

    # Set Windows subsystem (GUI application)
    set_target_properties(CoderBox PROPERTIES
        WIN32_EXECUTABLE TRUE
    )

elseif(APPLE)
    target_link_libraries(CoderBox PRIVATE
        ${COCOA_LIBRARY}
        ${COREGRAPHICS_LIBRARY}
    )
    
    # Set macOS bundle properties
    set_target_properties(CoderBox PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "CoderBox"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_GUI_IDENTIFIER "dev.ultracanvas.ultraide"
    )
endif()

add_custom_target(copy_assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_LIST_DIR}/Resources ${CMAKE_CURRENT_BINARY_DIR}/share/CoderBox
)
add_dependencies(CoderBox copy_assets)

# ============================================================================
# STATIC LIBRARY TARGET (for embedding/testing)
# ============================================================================

add_library(CoderBoxLib STATIC
    ${CODERBOX_PROJECT_SOURCES}
    ${CODERBOX_BUILD_SOURCES}
    ${CODERBOX_PLUGIN_SOURCES}
    ${CODERBOX_ALL_HEADERS}
)

target_include_directories(CoderBoxLib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(CoderBoxLib PUBLIC
    UltraCanvas
    Threads::Threads
)

# ============================================================================
# INSTALLATION
# ============================================================================

include(GNUInstallDirs)

# Install executable
install(TARGETS CoderBox
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# Install library
install(TARGETS CoderBoxLib
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

# Install headers
install(FILES ${CODERBOX_ALL_HEADERS}
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/CoderBox
)

# Install resources
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Resources")
    install(DIRECTORY Resources/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/CoderBox
        FILES_MATCHING 
            PATTERN "*.png"
            PATTERN "*.svg"
            PATTERN "*.ico"
            PATTERN "*.theme"
    )
endif()

endif() # CODERBOX_BUILD_APP

# ============================================================================
# TESTING
# ============================================================================

if(CODERBOX_BUILD_TESTS)
    enable_testing()

    # The build code alone - the build manager, the output parsers, the
    # plugins and the project file - which includes nothing of UltraCanvas
    add_library(CoderBoxBuildCore STATIC
        Project/UCCoderBoxProject.cpp
        ${CODERBOX_BUILD_SOURCES}
        ${CODERBOX_PLUGIN_SOURCES}
    )
    target_include_directories(CoderBoxBuildCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(CoderBoxBuildCore PUBLIC Threads::Threads)

    # The compiler-output parsers against lines real toolchains print (Windows
    # paths, MSVC, MSBuild, dotnet, fpc, CR LF ...): runs without any compiler
    add_executable(CoderBoxParserTests
        Tests/test_output_parsers.cpp
    )
    target_link_libraries(CoderBoxParserTests PRIVATE CoderBoxBuildCore)
    add_test(NAME OutputParsers COMMAND CoderBoxParserTests)

    # The compilers on this computer, run for real (each one skipped when it
    # is not installed, unless CODERBOX_REQUIRE_TOOLCHAINS names it)
    add_executable(CoderBoxToolchainTests
        Tests/test_toolchains.cpp
    )
    target_link_libraries(CoderBoxToolchainTests PRIVATE CoderBoxBuildCore)
    add_test(NAME Toolchains COMMAND CoderBoxToolchainTests)
    set_tests_properties(Toolchains PROPERTIES TIMEOUT 1800)

    # The programs CoderBox talks to while they run, all started through
    # PipedProcess: gdb's process and the debug manager over it, and the
    # launchers the app does not build yet (the LLDB plugin, the Debug Adapter
    # Protocol client, the test debugger and its Google Test and Catch2
    # adapters) - compiled here so they keep compiling, and run against a
    # stand-in for each program; and the Lua plugin's REPL (with the build
    # code), with Lua itself
    add_library(CoderBoxLaunchers STATIC
        Debug/Core/UCDebugManager.cpp
        Debug/Breakpoints/UCBreakpointManager.cpp
        Debug/Breakpoints/UCWatchManager.cpp
        Debug/GDB/UCGDBProcess.cpp
        Debug/GDB/UCGDBMIParser.cpp
        Debug/GDB/UCGDBPlugin.cpp
        Debug/GDB/UCGDBPluginCommands.cpp
        Debug/GDB/UCGDBPluginInspection.cpp
        Debug/Breakpoints/UCLLDBPlugin.cpp
        Debug/DAP/UCDAPClient.cpp
        Debug/DAP/UCDAPTypes.cpp
        Debug/DAP/UCDAPDebuggerPlugin.cpp
        Debug/Testing/UCTestTypes.cpp
        Debug/Testing/UCTestDebugger.cpp
        Debug/Testing/UCGoogleTestAdapter.cpp
        Debug/Testing/UCCatch2Adapter.cpp
    )
    target_link_libraries(CoderBoxLaunchers PUBLIC CoderBoxBuildCore)
    # nlohmann/json, which the DAP client reads its messages with: UltraCanvas's
    # copy (CI's tests job, without the submodule, fetches that one file)
    set(CODERBOX_JSON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/UltraCanvas/UltraCanvas/third_party)
    if(NOT EXISTS ${CODERBOX_JSON_DIR}/nlohmann/json.hpp)
        message(FATAL_ERROR "nlohmann/json.hpp is not in ${CODERBOX_JSON_DIR}: "
                            "run git submodule update --init UltraCanvas")
    endif()
    target_include_directories(CoderBoxLaunchers PRIVATE ${CODERBOX_JSON_DIR})
    if(WIN32)
        target_link_libraries(CoderBoxLaunchers PUBLIC ws2_32)   # the DAP client's socket
    endif()
    add_executable(CoderBoxStandIn Tests/standin_program.cpp)
    target_link_libraries(CoderBoxStandIn PRIVATE CoderBoxBuildCore)
    add_executable(CoderBoxLauncherTests Tests/test_launchers.cpp)
    target_link_libraries(CoderBoxLauncherTests PRIVATE CoderBoxLaunchers)
    add_test(NAME Launchers COMMAND CoderBoxLauncherTests $<TARGET_FILE:CoderBoxStandIn>)
    set_tests_properties(Launchers PROPERTIES TIMEOUT 600)
endif()

# ============================================================================
# DOCUMENTATION
# ============================================================================

if(CODERBOX_BUILD_DOCS)
    find_package(Doxygen QUIET)
    
    if(Doxygen_FOUND)
        set(DOXYGEN_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/docs")
        set(DOXYGEN_PROJECT_NAME "CoderBox")
        set(DOXYGEN_PROJECT_BRIEF "Integrated Development Environment for ULTRA OS")
        set(DOXYGEN_EXTRACT_ALL YES)
        set(DOXYGEN_EXTRACT_PRIVATE YES)
        set(DOXYGEN_GENERATE_HTML YES)
        set(DOXYGEN_GENERATE_LATEX NO)
        
        doxygen_add_docs(docs
            ${CODERBOX_ALL_HEADERS}
            COMMENT "Generating API documentation with Doxygen"
        )
    else()
        message(STATUS "Doxygen not found, documentation will not be built")
    endif()
endif()

# ============================================================================
# PACKAGING
# ============================================================================

set(CPACK_PACKAGE_NAME "CoderBox")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY ${PROJECT_DESCRIPTION})
set(CPACK_PACKAGE_VENDOR "UltraCanvas Framework")
set(CPACK_PACKAGE_CONTACT "stefan@ultracanvas.dev")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
    set(CPACK_RESOURCE_FILE_README "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
endif()

# Platform-specific packaging
if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
    set(CPACK_NSIS_DISPLAY_NAME "CoderBox")
    set(CPACK_NSIS_PACKAGE_NAME "CoderBox")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop;ZIP")
    set(CPACK_DMG_VOLUME_NAME "CoderBox")
else()
    set(CPACK_GENERATOR "TGZ;DEB;RPM")
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6, libstdc++6, libx11-6")
    set(CPACK_RPM_PACKAGE_REQUIRES "glibc, libstdc++, libX11")
endif()

include(CPack)

# ============================================================================
# SUMMARY
# ============================================================================

message(STATUS "")
message(STATUS "========================================")
message(STATUS "  CoderBox Build Configuration")
message(STATUS "========================================")
message(STATUS "  Version:        ${PROJECT_VERSION}")
message(STATUS "  Build Type:     ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++ Standard:   ${CMAKE_CXX_STANDARD}")
message(STATUS "  Compiler:       ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "")
message(STATUS "  Plugins Enabled:")
message(STATUS "    GCC/G++:      ${CODERBOX_PLUGIN_GCC}")
message(STATUS "    FreePascal:   ${CODERBOX_PLUGIN_FREEPASCAL}")
message(STATUS "    Rust:         ${CODERBOX_PLUGIN_RUST}")
message(STATUS "    Python:       ${CODERBOX_PLUGIN_PYTHON}")
message(STATUS "    Java:         ${CODERBOX_PLUGIN_JAVA}")
message(STATUS "    Go:           ${CODERBOX_PLUGIN_GO}")
message(STATUS "    C#:           ${CODERBOX_PLUGIN_CSHARP}")
message(STATUS "    Fortran:      ${CODERBOX_PLUGIN_FORTRAN}")
message(STATUS "    Lua:          ${CODERBOX_PLUGIN_LUA}")
message(STATUS "")
message(STATUS "  Options:")
message(STATUS "    Build Tests:  ${CODERBOX_BUILD_TESTS}")
message(STATUS "    Build Docs:   ${CODERBOX_BUILD_DOCS}")
message(STATUS "    Sanitizers:   ${CODERBOX_ENABLE_SANITIZERS}")
message(STATUS "========================================")
message(STATUS "")
