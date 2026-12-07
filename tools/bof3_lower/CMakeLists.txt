cmake_minimum_required(VERSION 3.20)
project(bof3_lower LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LLVM CONFIG REQUIRED)
find_package(Clang CONFIG REQUIRED)

message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR})")
message(STATUS "Found Clang (${Clang_DIR})")

# Locate Clang's builtin resource directory for in-process preprocessing.
find_program(BOF3_CLANG_EXECUTABLE NAMES clang)
if(BOF3_CLANG_EXECUTABLE)
    execute_process(
        COMMAND "${BOF3_CLANG_EXECUTABLE}" -print-resource-dir
        OUTPUT_VARIABLE BOF3_CLANG_RESOURCE_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
else()
    set(BOF3_CLANG_RESOURCE_DIR "")
endif()

add_executable(bof3_lower
    src/config.cpp
    src/patcher.cpp
    src/preprocessor.cpp
    src/pass_types.cpp
    src/pass_exprs.cpp
    src/pass_overlay.cpp
    src/lowerer.cpp
    src/main.cpp
)

target_include_directories(bof3_lower PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_include_directories(bof3_lower SYSTEM PRIVATE
    ${LLVM_INCLUDE_DIRS}
    ${CLANG_INCLUDE_DIRS}
)

target_compile_definitions(bof3_lower PRIVATE
    ${LLVM_DEFINITIONS_LIST}
    BOF3_CLANG_RESOURCE_DIR="${BOF3_CLANG_RESOURCE_DIR}"
)

target_compile_options(bof3_lower PRIVATE
    -Wall
    -Wextra
    -Werror
    -fno-rtti
)

if(TARGET clang-cpp AND TARGET LLVM)
    target_link_libraries(bof3_lower PRIVATE clang-cpp LLVM)
elseif(TARGET clang-cpp)
    target_link_libraries(bof3_lower PRIVATE clang-cpp)
else()
    target_link_libraries(bof3_lower PRIVATE
        clangTooling
        clangFrontend
        clangDriver
        clangSerialization
        clangParse
        clangSema
        clangAnalysis
        clangAST
        clangBasic
        clangLex
        clangRewrite
    )
endif()

enable_testing()
add_test(
    NAME bof3_lower_suite
    COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.sh" "$<TARGET_FILE:bof3_lower>"
)
