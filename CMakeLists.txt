cmake_minimum_required(VERSION 3.24)

project(cx VERSION 0.1.0 LANGUAGES CXX)

option(CX_BUILD_TESTS "Build cx tests" ON)
option(CX_WERROR "Treat compiler warnings as errors" OFF)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus)
    if(CX_WERROR)
        add_compile_options(/WX)
    endif()
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    if(CX_WERROR)
        add_compile_options(-Werror)
    endif()
endif()

set(CX_SOURCES
    src/core/report.cpp
    src/core/adapters.cpp
    src/models/models.cpp
)

add_library(cx STATIC ${CX_SOURCES})
add_library(cx::cx ALIAS cx)
target_include_directories(cx PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(cx PUBLIC cxx_std_20)

add_executable(cx_cli src/cli/main.cpp)
set_target_properties(cx_cli PROPERTIES OUTPUT_NAME cx)
target_link_libraries(cx_cli PRIVATE cx)

if(CX_BUILD_TESTS)
    enable_testing()
    add_executable(cx_tests tests/test_main.cpp)
    target_link_libraries(cx_tests PRIVATE cx)
    target_include_directories(cx_tests PRIVATE src)
    add_test(NAME cx_tests COMMAND cx_tests)
endif()

install(TARGETS cx cx_cli
    EXPORT cxTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES
    LICENSE
    README.md
    CITATION.cff
    CHANGELOG.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
install(EXPORT cxTargets
    FILE cxTargets.cmake
    NAMESPACE cx::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cx
)

configure_package_config_file(
    cmake/cxConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/cxConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cx
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/cxConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/cxConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/cxConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cx
)

# Source tarball packaging: cpack --config CPackSourceConfig.cmake
set(CPACK_PACKAGE_NAME cx)
set(CPACK_PACKAGE_VENDOR "cx contributors")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Model-relative complexity profiler for bytes, text, source, images, expressions, series, and graphs")
set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE)
# CPack archives the working tree. Generate release archives from a clean
# checkout so untracked local files are not included.
set(CPACK_SOURCE_IGNORE_FILES
    "/build/;/out/;/.git/;/.github/;~$;\\.user$")
set(CPACK_SOURCE_GENERATOR "TGZ")

include(CPack)

