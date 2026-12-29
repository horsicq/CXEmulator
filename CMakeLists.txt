cmake_minimum_required(VERSION 3.20)

project(CXEmulator
    VERSION 0.1.0
    DESCRIPTION "Universal emulator: one console binary runs every guest, plus desktop frontends"
    LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)

# Compile only the optional format streams used by this application.
if(NOT TARGET xxfclib::xxfclib)
    set(XXFC_ENABLE_STREAM_DATASTRUCTS OFF)
    set(XXFC_ENABLE_STREAM_IMPORT OFF)
    set(XXFC_ENABLE_STREAM_EXPORT OFF)
    set(XXFC_ENABLE_STREAM_RESOURCES OFF)
    set(XXFC_ENABLE_STREAM_METADATA OFF)
    set(XXFC_ENABLE_STREAM_SYMBOLS OFF)
    # The standalone DIE engine archive is not used by the emulator.
    set(XXFC_BUILD_DIE_ENGINE OFF CACHE BOOL "Do not build the separate static DIE engine")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(CXEMULATOR_BUILD_CONSOLE "Build the command-line emulator" ON)
option(CXEMULATOR_BUILD_TUI "Build the terminal emulator" ON)
option(CXEMULATOR_BUILD_GUI "Build the native desktop emulator" ON)
if(NOT CXEMULATOR_BUILD_CONSOLE AND NOT CXEMULATOR_BUILD_TUI AND NOT CXEMULATOR_BUILD_GUI)
    message(FATAL_ERROR "Enable at least one CXEmulator frontend")
endif()

function(cxemulator_configure target)
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_definitions(${target} PRIVATE CXEMULATOR_VERSION="${CXEmulator_VERSION}")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(UNIX)
            target_compile_definitions(${target} PRIVATE _POSIX_C_SOURCE=200809L)
        endif()
    endif()
endfunction()

set(_cx_libraries "${CMAKE_CURRENT_SOURCE_DIR}/dep")
if(NOT EXISTS "${_cx_libraries}/xxemul/CMakeLists.txt")
    set(_cx_libraries "${CMAKE_CURRENT_SOURCE_DIR}/../_mylibs")
endif()

set(CXEMULATOR_CDISASM_SOURCE_DIR "${_cx_libraries}/cdisasm"
    CACHE PATH "Path to the cdisasm source checkout")
set(CXEMULATOR_XXEMUL_SOURCE_DIR "${_cx_libraries}/xxemul"
    CACHE PATH "Path to the xxemul source checkout")
set(CXEMULATOR_XXBYTE_SOURCE_DIR "${_cx_libraries}/xxbyte"
    CACHE PATH "Path to the xxbyte source checkout")
set(CXEMULATOR_XXFCLIB_SOURCE_DIR "${_cx_libraries}/xxfclib"
    CACHE PATH "Path to the xxfclib source checkout")

foreach(_dependency cdisasm xxemul xxbyte xxfclib)
    string(TOUPPER "${_dependency}" _dependency_upper)
    set(_dependency_dir "${CXEMULATOR_${_dependency_upper}_SOURCE_DIR}")
    if(NOT EXISTS "${_dependency_dir}/CMakeLists.txt")
        message(FATAL_ERROR
            "${_dependency} was not found at ${_dependency_dir}. "
            "Set CXEMULATOR_${_dependency_upper}_SOURCE_DIR to its source checkout.")
    endif()
endforeach()
unset(_dependency)
unset(_dependency_upper)
unset(_dependency_dir)

# xxemul embeds these dependencies when their targets do not already exist.
# Set their paths explicitly so the project works from this standalone folder.
set(XXEMUL_CDISASM_SOURCE_DIR "${CXEMULATOR_CDISASM_SOURCE_DIR}" CACHE PATH "" FORCE)
set(XXEMUL_XXBYTE_SOURCE_DIR "${CXEMULATOR_XXBYTE_SOURCE_DIR}" CACHE PATH "" FORCE)
set(XXEMUL_XXFCLIB_SOURCE_DIR "${CXEMULATOR_XXFCLIB_SOURCE_DIR}" CACHE PATH "" FORCE)
set(XXEMUL_BUILD_CLI OFF CACHE BOOL "Build only the CXEmulator frontend" FORCE)
set(XXEMUL_BUILD_VIEWER OFF CACHE BOOL "Build only the CXEmulator frontend" FORCE)
set(XXEMUL_BUILD_TESTS OFF CACHE BOOL "Build only the CXEmulator frontend" FORCE)

# The universal console links every guest backend. The Windows backend runs
# managed PE images (DOTNET), and the CP/M backend needs the CP/M runtime; both
# must be enabled before xxemul is added. Guest platforms/architectures are left
# at their "all" default so every backend is compiled in.
if(CXEMULATOR_BUILD_CONSOLE)
    set(XXFC_EMUL_DEBUGSCRIPT ON)
    set(XXEMUL_ENABLE_DOTNET ON)
    set(XXEMUL_ENABLE_CPM ON)
endif()

if(NOT TARGET xxemul::xxemul)
    add_subdirectory("${CXEMULATOR_XXEMUL_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/deps/xxemul" EXCLUDE_FROM_ALL)
endif()

if(NOT TARGET cdisasm::cdisasm OR NOT TARGET xxbyte::xxbyte OR
   NOT TARGET xxfclib::xxfclib OR NOT TARGET xxemul::xxemul)
    message(FATAL_ERROR "CXEmulator requires cdisasm, xxemul, xxbyte, and xxfclib targets")
endif()

add_library(cxemulator_core STATIC src/session.c src/session.h)
target_include_directories(cxemulator_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(cxemulator_core PUBLIC
    xxemul::xxemul
    cdisasm::cdisasm
    xxbyte::xxbyte
    xxfclib::xxfclib)
cxemulator_configure(cxemulator_core)

# Every frontend (console/TUI/GUI) is now the universal emulator: one binary
# that links every guest backend and dispatches by detected image format. They
# all build from xxemul's shared retro front end via cx_universal_frontends;
# the old session.c-based ui.c/tui.c/gui.c are no longer built (cxemulator_core
# and its test are kept, as session.c remains a small generic library API).
if(CXEMULATOR_BUILD_CONSOLE OR CXEMULATOR_BUILD_TUI OR CXEMULATOR_BUILD_GUI)
    # retro_disasm links xxdebugscript, so every frontend needs it.
    include("${CXEMULATOR_XXEMUL_SOURCE_DIR}/cmake/DebugScript.cmake")
    set(CXEMULATOR_XXDEBUGSCRIPT_LIBRARY_ROOT "${_cx_libraries}"
        CACHE PATH "Directory containing the xxdebugscript source checkout")
    cx_add_debugscript("${CXEMULATOR_XXDEBUGSCRIPT_LIBRARY_ROOT}")

    # Only the GUI needs a native xxwidgets backend; console and TUI do not.
    if(CXEMULATOR_BUILD_GUI AND NOT TARGET xxwidgets::xxwidgets)
        set(CXEMULATOR_XXWIDGETS_SOURCE_DIR "${_cx_libraries}/xxwidgets"
            CACHE PATH "Path to the xxwidgets source checkout")
        if(NOT EXISTS "${CXEMULATOR_XXWIDGETS_SOURCE_DIR}/CMakeLists.txt")
            message(FATAL_ERROR "Set CXEMULATOR_XXWIDGETS_SOURCE_DIR to the xxwidgets checkout")
        endif()
        function(cxemulator_add_widgets)
            set(BUILD_SHARED_LIBS OFF)
            set(XXWIDGETS_BUILD_EXAMPLES OFF)
            set(XXWIDGETS_BUILD_TESTS OFF)
            set(XXWIDGETS_BUILD_SETTINGS ON)
            set(XXWIDGETS_USE_XXFCLIB_TARGET ON)
            set(XXWIDGETS_BUILD_INSPECTORS OFF)
            set(XXWIDGETS_BUILD_DEBUGGER OFF)
            set(XXWIDGETS_BUILD_EMULATOR ON)
            set(XXWIDGETS_XXFCLIB_DIR "${CXEMULATOR_XXFCLIB_SOURCE_DIR}")
            if(XXWIDGETS_NATIVE_BACKEND STREQUAL "none")
                message(FATAL_ERROR "CXEmulator GUI requires a native xxwidgets backend")
            endif()
            add_subdirectory("${CXEMULATOR_XXWIDGETS_SOURCE_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/deps/xxwidgets" EXCLUDE_FROM_ALL)
        endfunction()
        cxemulator_add_widgets()
    endif()
    if(CXEMULATOR_BUILD_GUI)
        cx_add_xxvis("${_cx_libraries}")
    endif()

    include("${CXEMULATOR_XXEMUL_SOURCE_DIR}/cmake/UniversalFrontend.cmake")
    cx_universal_frontends(CXEmulator
        ${CXEMULATOR_BUILD_CONSOLE} ${CXEMULATOR_BUILD_TUI} ${CXEMULATOR_BUILD_GUI})
endif()

if(BUILD_TESTING)
    add_executable(cxemulator_session_tests tests/test_session.c)
    target_link_libraries(cxemulator_session_tests PRIVATE cxemulator_core)
    cxemulator_configure(cxemulator_session_tests)
    add_test(NAME cxemulator.session COMMAND cxemulator_session_tests)
    add_executable(cxemulator_com_kind_tests tests/test_com_kind.c
        "${CXEMULATOR_XXEMUL_SOURCE_DIR}/src/sharedemulator/com_kind.c")
    target_include_directories(cxemulator_com_kind_tests PRIVATE
        "${CXEMULATOR_XXEMUL_SOURCE_DIR}/src/sharedemulator")
    cxemulator_configure(cxemulator_com_kind_tests)
    add_test(NAME cxemulator.com_kind COMMAND cxemulator_com_kind_tests)
    if(CXEMULATOR_BUILD_CONSOLE)
        add_executable(cxemulator_program_name_tests tests/test_program_name.c)
        cxemulator_configure(cxemulator_program_name_tests)
        add_test(NAME cxemulator.program_name COMMAND cxemulator_program_name_tests $<TARGET_FILE:CXEmulator>)
    endif()
endif()
