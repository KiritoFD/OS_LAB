file(GLOB kernel_sources CONFIGURE_DEPENDS "*.c" "*.S")
option(OS_LAB_PROC_TEST_STATS_STUBS
       "Link test-only no-op FS/IPC stats hooks for the isolated process owner build"
       OFF)
list(REMOVE_ITEM kernel_sources
     "${CMAKE_CURRENT_SOURCE_DIR}/proc_test_stats.c")
if(OS_LAB_PROC_TEST_STATS_STUBS)
    list(APPEND kernel_sources "${CMAKE_CURRENT_SOURCE_DIR}/proc_test_stats.c")
endif()
add_library(kernelx STATIC ${kernel_sources})
set_property(SOURCE ${kernel_sources} PROPERTY LANGUAGE C)
