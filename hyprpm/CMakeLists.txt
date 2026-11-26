cmake_minimum_required(VERSION 3.19)

project(
    hyprpm
    DESCRIPTION "A Hyprland Plugin Manager"
)

file(GLOB_RECURSE SRCFILES CONFIGURE_DEPENDS "src/*.cpp")

set(CMAKE_CXX_STANDARD 23)

pkg_check_modules(hyprpm_deps REQUIRED IMPORTED_TARGET tomlplusplus hyprutils>=0.7.0)

if (NOT TARGET glaze::glaze)
    find_package(glaze 7...<8 QUIET)
endif()
if (NOT CMAKE_SYSTEM_NAME MATCHES "OpenBSD")
    if (NOT glaze_FOUND AND NOT TARGET glaze::glaze)
        set(GLAZE_VERSION v7.2.0)
        message(STATUS "hyprpm: glaze dependency not found, retrieving ${GLAZE_VERSION} with FetchContent")
        include(FetchContent)
        FetchContent_Declare(
            glaze
            GIT_REPOSITORY https://github.com/stephenberry/glaze.git
            GIT_TAG ${GLAZE_VERSION}
            GIT_SHALLOW TRUE
            EXCLUDE_FROM_ALL
        )
        FetchContent_MakeAvailable(glaze)
    endif()
endif()

add_executable(hyprpm ${SRCFILES})
set_target_properties(hyprpm PROPERTIES CXX_VISIBILITY_PRESET hidden)

target_link_libraries(hyprpm PUBLIC PkgConfig::hyprpm_deps glaze::glaze)

if(BUILD_TESTING)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
    include(GoogleTest)

    set(HYPRPM_TEST_SOURCES ${SRCFILES})
    list(FILTER HYPRPM_TEST_SOURCES EXCLUDE REGEX "/main\\.cpp$")

    add_executable(hyprpm_gtests tests/DataState.cpp ${HYPRPM_TEST_SOURCES})
    target_compile_definitions(hyprpm_gtests PRIVATE HYPRPM_TESTING)
    target_link_libraries(hyprpm_gtests PUBLIC PkgConfig::hyprpm_deps glaze::glaze GTest::gtest_main)
    gtest_discover_tests(hyprpm_gtests)
endif()

# binary
install(TARGETS hyprpm)

# shell completions
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/hyprpm.bash
        DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions
        RENAME hyprpm)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/hyprpm.fish
        DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/hyprpm.zsh
        DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions
        RENAME _hyprpm)
