cmake_minimum_required(VERSION 3.16)

project(fs-test VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS True)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

include_directories(../..)

set(compiler_warnings "-Wall -Wextra")
set(compiler_flags "${compiler_warnings} \
    -O1 -ftree-pre -g \
    -fno-omit-frame-pointer \
    -fsanitize=undefined -fno-sanitize-recover=all \
    -fno-sanitize=alignment")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${compiler_flags}")
set(CMAKE_CXX_FLAGS "${CMAKE_C_FLAGS} ${compiler_flags}")

file(GLOB mock_sources CONFIGURE_DEPENDS "mock/*.cpp")
add_library(mock STATIC ${mock_sources})

file(GLOB fs_sources CONFIGURE_DEPENDS "../*.c")
add_library(fs STATIC ${fs_sources} "instrument.c")
target_compile_options(fs PUBLIC "-fno-builtin")

add_executable(inode_test inode_test.cpp mock/proc.cpp)
target_link_libraries(inode_test fs mock pthread)

add_executable(cache_test cache_test.cpp)
# The official test uses std::sort/std::unique without including <algorithm>.
# Supply the missing declaration at build time without changing the test logic.
target_compile_options(cache_test PRIVATE "-include" "algorithm")
target_link_libraries(cache_test fs mock pthread)

# Separate performance harness: the official cache_test remains unchanged.
add_executable(cache_bench ../bench/cache_bench.cpp)
target_link_libraries(cache_bench fs mock pthread)
add_executable(cache_crash_test ../bench/cache_crash_test.cpp)
target_link_libraries(cache_crash_test fs mock pthread)
add_executable(cache_pool_test ../bench/cache_pool_test.cpp)
target_link_libraries(cache_pool_test fs mock pthread)
add_executable(cache_alloc_bench ../bench/cache_alloc_bench.cpp)
target_link_libraries(cache_alloc_bench fs mock pthread)
add_executable(cache_alloc_scan_bench ../bench/cache_alloc_scan_bench.cpp)
target_link_libraries(cache_alloc_scan_bench fs mock pthread)
add_executable(cache_alloc_test ../bench/cache_alloc_test.cpp)
target_link_libraries(cache_alloc_test fs mock pthread)
add_executable(cache_handoff_test ../bench/cache_handoff_test.cpp)
target_link_libraries(cache_handoff_test fs mock pthread)
add_executable(inode_lookup_test ../bench/inode_lookup_test.cpp mock/proc.cpp)
target_link_libraries(inode_lookup_test fs mock pthread)
add_executable(inode_lookup_bench ../bench/inode_lookup_bench.cpp mock/proc.cpp)
target_link_libraries(inode_lookup_bench fs mock pthread)
add_executable(inode_directory_test ../bench/inode_directory_test.cpp mock/proc.cpp)
target_link_libraries(inode_directory_test fs mock pthread)
add_executable(inode_directory_bench ../bench/inode_directory_bench.cpp mock/proc.cpp)
target_link_libraries(inode_directory_bench fs mock pthread)
add_executable(inode_alloc_test ../bench/inode_alloc_test.cpp mock/proc.cpp)
target_link_libraries(inode_alloc_test fs mock pthread)
add_executable(inode_alloc_bench ../bench/inode_alloc_bench.cpp mock/proc.cpp)
target_link_libraries(inode_alloc_bench fs mock pthread)
add_executable(inode_index_test ../bench/inode_index_test.cpp)
target_link_libraries(inode_index_test fs mock pthread)
add_executable(inode_index_bench ../bench/inode_index_bench.cpp)
target_link_libraries(inode_index_bench fs mock pthread)
add_executable(inode_write_test ../bench/inode_write_test.cpp mock/proc.cpp)
target_link_libraries(inode_write_test fs mock pthread)
add_executable(inode_write_bench ../bench/inode_write_bench.cpp mock/proc.cpp)
target_link_libraries(inode_write_bench fs mock pthread)
add_executable(inode_clear_test ../bench/inode_clear_test.cpp mock/proc.cpp)
target_link_libraries(inode_clear_test fs mock pthread)
add_executable(inode_clear_bench ../bench/inode_clear_bench.cpp mock/proc.cpp)
target_link_libraries(inode_clear_bench fs mock pthread)
add_executable(inode_map_bench ../bench/inode_map_bench.cpp mock/proc.cpp)
target_link_libraries(inode_map_bench fs mock pthread)
add_executable(inode_map_test ../bench/inode_map_test.cpp mock/proc.cpp)
target_link_libraries(inode_map_test fs mock pthread)
add_executable(file_io_test ../bench/file_io_test.cpp mock/proc.cpp)
target_link_libraries(file_io_test fs mock pthread)
add_executable(file_table_test ../bench/file_table_test.cpp ../bench/file_table_stubs.cpp mock/proc.cpp)
target_link_libraries(file_table_test fs mock pthread)
add_executable(file_table_bench ../bench/file_table_bench.cpp ../bench/file_table_stubs.cpp mock/proc.cpp)
target_link_libraries(file_table_bench fs mock pthread)
