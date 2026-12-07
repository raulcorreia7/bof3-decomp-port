if(WIN32)
    set(_os_src memory_windows.cpp)
else()
    set(_os_src memory_posix.cpp)
endif()

add_library(bof3_os STATIC ${_os_src})
target_include_directories(bof3_os PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
    bof3_os
    PUBLIC bof3_log
    PRIVATE bof3_port_warnings
)
