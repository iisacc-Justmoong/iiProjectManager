cmake_minimum_required(VERSION 3.24)
project(iiProjectManager VERSION 0.1.0 LANGUAGES CXX)
include(./cmake/ModuleImports.cmake)
include(cmake/InstallPrefix.cmake)
project_set_install_prefix()
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
if(PROJECT_IS_TOP_LEVEL AND UNIX AND CMAKE_CURRENT_BINARY_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/build")
    include(cmake/ResourceLinks.cmake)
    project_compat_links("${CMAKE_CURRENT_SOURCE_DIR}/resources" "${CMAKE_CURRENT_BINARY_DIR}")
endif()

option(BUILD_SHARED_LIBS "Build iiProjectManager as shared libraries" ON)
option(IIPROJECTMANAGER_WITH_SQLITE "Build the optional, caller-owned SQLite index" ON)

foreach(_header ProjectManager.h SqliteIndex.h)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/include/iiProjectManager/${_header}"
        CONTENT "#pragma once\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/${_header}\"\n")
endforeach()

add_library(iiProjectManager src/ProjectManager.cpp src/ProjectCodec.cpp
    src/ProjectValidation.cpp src/ProjectQuery.cpp)
add_library(iiProjectManager::iiProjectManager ALIAS iiProjectManager)
target_compile_features(iiProjectManager PUBLIC cxx_std_23)
set_target_properties(iiProjectManager PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(iiProjectManager PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/iiProjectManager>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_include_directories(iiProjectManager SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/vendor)

if(IIPROJECTMANAGER_WITH_SQLITE)
    find_package(SQLite3 3.24 REQUIRED)
    if(NOT TARGET SQLite3::SQLite3)
        add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
    endif()
    add_library(iiProjectManagerSqlite src/SqliteIndex.cpp)
    add_library(iiProjectManager::Sqlite ALIAS iiProjectManagerSqlite)
    set_target_properties(iiProjectManagerSqlite PROPERTIES EXPORT_NAME Sqlite CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
    target_compile_features(iiProjectManagerSqlite PUBLIC cxx_std_23)
    target_link_libraries(iiProjectManagerSqlite PUBLIC iiProjectManager::iiProjectManager PRIVATE SQLite3::SQLite3)
    target_include_directories(iiProjectManagerSqlite SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/vendor)
endif()

set(_project_runtime_targets iiProjectManager)
if(IIPROJECTMANAGER_WITH_SQLITE)
    list(APPEND _project_runtime_targets iiProjectManagerSqlite)
endif()
foreach(_target IN LISTS _project_runtime_targets)
    set_target_properties(${_target} PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
    if(BUILD_SHARED_LIBS AND CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set_target_properties(${_target} PROPERTIES FRAMEWORK TRUE FRAMEWORK_VERSION A
            MACOSX_FRAMEWORK_IDENTIFIER "com.iisacc.${_target}")
    elseif(BUILD_SHARED_LIBS AND APPLE)
        set_property(TARGET ${_target} APPEND PROPERTY INSTALL_RPATH "@loader_path")
    elseif(BUILD_SHARED_LIBS AND UNIX)
        set_property(TARGET ${_target} APPEND PROPERTY INSTALL_RPATH "$ORIGIN")
    endif()
endforeach()

if(MSVC)
    target_compile_options(iiProjectManager PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(iiProjectManager PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_project_user_home "$ENV{HOME}")
    if(_project_user_home STREQUAL "")
        set(_project_user_home "$ENV{USERPROFILE}")
    endif()
    set(IIPROJECTMANAGER_TEST_PROVIDER_PYTHON_DIR "auto" CACHE STRING "Optional Python resource-test adapter path")
    function(project_resource_test name)
        add_test(NAME "${name}" COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/resource_runner.py"
            "${IIPROJECTMANAGER_TEST_PROVIDER_PYTHON_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources" ${ARGN})
    endfunction()
    project_resource_test(iiProjectManager.resource_runner "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resource_runner.py")
    add_test(NAME iiProjectManager.install_prefix COMMAND "${CMAKE_COMMAND}"
        "-DHELPER=${CMAKE_CURRENT_SOURCE_DIR}/cmake/InstallPrefix.cmake"
        "-DEXPECTED=${_project_user_home}/.local/SDK/iiProjectManager"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/install_prefix.cmake")
    add_test(NAME iiProjectManager.build_tree_consumer COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DBUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}"
        "-DBUILD_GENERATOR=${CMAKE_GENERATOR}" "-DBUILD_CONFIG=$<CONFIG>"
        "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DCTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/build_tree_consumer.cmake")
    unset(_project_user_home)
    if(UNIX)
        project_resource_test(iiProjectManager.resource_links "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resource_links.py" "${CMAKE_COMMAND}"
            "${IIPROJECTMANAGER_TEST_PROVIDER_PYTHON_DIR}" "@WORK@")
    endif()
    add_executable(iiProjectManagerTests tests/project_tests.cpp)
    target_link_libraries(iiProjectManagerTests PRIVATE iiProjectManager::iiProjectManager)
    target_include_directories(iiProjectManagerTests SYSTEM PRIVATE src/vendor)
    foreach(suite lifecycle semantics permissions transaction discovery portability)
        add_test(NAME iiProjectManager.${suite} COMMAND iiProjectManagerTests ${suite})
        set_tests_properties(iiProjectManager.${suite} PROPERTIES TIMEOUT 60)
    endforeach()
    if(BUILD_SHARED_LIBS AND NOT CMAKE_CROSSCOMPILING)
        add_test(NAME iiProjectManager.shared_link COMMAND ${CMAKE_COMMAND}
            "-DIMAGE=$<TARGET_FILE:iiProjectManagerTests>"
            "-DEXPECTED=$<TARGET_FILE:iiProjectManager>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/shared_link.cmake")
    endif()
    if(IIPROJECTMANAGER_WITH_SQLITE)
        add_executable(iiProjectManagerIndexTests tests/sqlite_index_tests.cpp)
        target_link_libraries(iiProjectManagerIndexTests PRIVATE iiProjectManager::Sqlite SQLite3::SQLite3)
        add_test(NAME iiProjectManager.sqlite_index COMMAND iiProjectManagerIndexTests)
        set_tests_properties(iiProjectManager.sqlite_index PROPERTIES TIMEOUT 60)
        if(BUILD_SHARED_LIBS AND NOT CMAKE_CROSSCOMPILING)
            add_test(NAME iiProjectManager.sqlite_shared_link COMMAND ${CMAKE_COMMAND}
                "-DIMAGE=$<TARGET_FILE:iiProjectManagerIndexTests>"
                "-DEXPECTED=$<TARGET_FILE:iiProjectManagerSqlite>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/shared_link.cmake")
        endif()
    endif()
endif()

set(_package_dir ${CMAKE_INSTALL_LIBDIR}/cmake/iiProjectManager)
install(TARGETS iiProjectManager EXPORT iiProjectManagerTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} FRAMEWORK DESTINATION ${CMAKE_INSTALL_LIBDIR})
if(IIPROJECTMANAGER_WITH_SQLITE)
    install(TARGETS iiProjectManagerSqlite EXPORT iiProjectManagerTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} FRAMEWORK DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES src/SqliteIndex.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiProjectManager)
endif()
install(FILES src/ProjectManager.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiProjectManager)
install(EXPORT iiProjectManagerTargets NAMESPACE iiProjectManager:: DESTINATION ${_package_dir})
export(EXPORT iiProjectManagerTargets NAMESPACE iiProjectManager::
    FILE "${CMAKE_CURRENT_BINARY_DIR}/iiProjectManagerTargets.cmake")
configure_package_config_file(cmake/iiProjectManagerConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/iiProjectManagerConfig.cmake INSTALL_DESTINATION ${_package_dir})
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/iiProjectManagerConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/iiProjectManagerConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/iiProjectManagerConfigVersion.cmake DESTINATION ${_package_dir})
install(FILES README.md LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/iiProjectManager)
install(FILES src/vendor/nlohmann/LICENSE.MIT DESTINATION ${CMAKE_INSTALL_DATADIR}/iiProjectManager/licenses/nlohmann-json)
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DATADIR}/iiProjectManager/docs)
