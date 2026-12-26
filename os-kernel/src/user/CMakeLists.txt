file(GLOB user_sources CONFIGURE_DEPENDS "*.S")

add_library(user STATIC ${user_sources})

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_COMPILER ${aarch64_gcc})
set(CMAKE_ASM_COMPILER ${aarch64_gcc})

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/..)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../../musl/obj/include)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../../musl/arch/aarch64)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../../musl/arch/generic)

set(LIBC_SPEC_OUT ${CMAKE_CURRENT_BINARY_DIR}/../../musl-gcc.specs)
set(CMAKE_C_FLAGS "-specs ${LIBC_SPEC_OUT} -std=gnu99  -MMD -MP -static -fno-plt -fno-pic -fpie -z max-page-size=4096 -s")
set(CMAKE_EXE_LINKER_FLAGS "")

# Add targets here if needed
# Note: you need to add the new executable name to boot/CMakeLists.txt too! Check that
set(bin_list cat echo envcheck init ls sh mkdir usertests mkfs mmaptest)
set(tool_aliases ps kill sleep free vmstat df iostat pwd rm touch wc mv ln)
if(OS_LAB_EXTENDED_IMAGE)
    list(APPEND bin_list finaltests fdtest ipctest tools piotest dirtest
         ps kill sleep free vmstat df iostat pwd rm touch wc mv ln)
endif()
if(OS_LAB_PROC_TESTS)
    list(APPEND bin_list proctest execprobe estate)
endif()
if(OS_LAB_FAULT_INJECTION)
    list(APPEND bin_list oomtest crashtest)
endif()

add_custom_target(user_bin
    DEPENDS ${bin_list})
foreach(bin ${bin_list})
    if(bin STREQUAL "estate")
        add_executable(${bin} ${CMAKE_CURRENT_SOURCE_DIR}/execstateprobe/main.S)
        target_link_options(${bin} PRIVATE -nostdlib -nostartfiles
                           -Wl,-e,_start)
    elseif(bin IN_LIST tool_aliases)
        add_executable(${bin} ${CMAKE_CURRENT_SOURCE_DIR}/tools/main.c)
    else()
        add_executable(${bin} ${CMAKE_CURRENT_SOURCE_DIR}/${bin}/main.c)
    endif()
endforeach(bin)
if(OS_LAB_PROC_TESTS)
    target_sources(proctest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/proctest/contextprobe.S
        ${CMAKE_CURRENT_SOURCE_DIR}/proctest/execstate_launch.S)
endif()
