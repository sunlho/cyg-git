cmake_minimum_required(VERSION 3.30)
project(git C)

if(NOT WIN32 OR CYGWIN)
    message(FATAL_ERROR
        "cyg-git must be a native Windows executable. Use MinGW-w64 or MSVC, not Cygwin gcc.")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CYGWIN_GIT_BIN "C:/cygwin64/bin/git.exe" CACHE STRING "Path to Cygwin Git binary")
set(CYGWIN_PREFIX "/cygdrive/" CACHE STRING "Cygwin mount prefix")
configure_file(config.h.in config.h)

add_executable(${PROJECT_NAME} git.c)
target_link_libraries(git PRIVATE shell32)
target_include_directories(git PRIVATE ${CMAKE_BINARY_DIR})

if(MSVC)
    target_compile_options(git PRIVATE /W4)
else()
    target_compile_options(git PRIVATE -Wall -Wextra)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(mock_git tests/mock_git.c)
    target_link_libraries(mock_git PRIVATE shell32)
    add_executable(test_cyg_git tests/test_cyg_git.c)
    if(MSVC)
        target_compile_options(mock_git PRIVATE /W4)
        target_compile_options(test_cyg_git PRIVATE /W4)
    else()
        target_compile_options(mock_git PRIVATE -Wall -Wextra)
        target_compile_options(test_cyg_git PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME cyg_git_suite
             COMMAND test_cyg_git $<TARGET_FILE:git> $<TARGET_FILE:mock_git>)
endif()
