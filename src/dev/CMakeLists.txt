if(WIN32)
    set(_fault_src fault_windows.cpp)
else()
    set(_fault_src fault_posix.cpp)
endif()

add_library(
    bof3_dev
    STATIC
    call_redirect.cpp
    difftest.cpp
    ${_fault_src}
    x86_operand.cpp
)
target_include_directories(bof3_dev PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
    bof3_dev
    PUBLIC bof3_core
    PRIVATE bof3_port_warnings
)
