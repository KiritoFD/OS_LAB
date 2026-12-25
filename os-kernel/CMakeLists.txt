cmake_minimum_required(VERSION 3.16)

project(rpi-os VERSION 0.1.0 LANGUAGES C ASM)

# Optional early boot gates for reproducible Lab1/2/3 evidence. Normal builds
# leave these disabled so the allocator stress tests do not delay shell boot.
set(OS_LAB_GATE "0" CACHE STRING "Early lab gate: 0=off, 1=allocator, 2=process, 3=user VM, 4=slab selector benchmark")
option(OS_LAB_EXTENDED_IMAGE "Install all verification-only guest programs in a 4096-block filesystem image" OFF)
option(OS_EXTENDED_IMAGE "Compatibility alias for OS_LAB_EXTENDED_IMAGE" OFF)
option(OS_LAB_PROC_TESTS "Install process/Exec test probes in the guest image" OFF)
option(OS_LAB_FAULT_INJECTION "Enable deterministic allocator fault-injection tests" OFF)
set(OS_LAB_OPT_LEVEL "-Og" CACHE STRING "AArch64 code optimization level for controlled QEMU A/B runs")
if(NOT OS_LAB_OPT_LEVEL MATCHES "^-O([0-3sg]|fast)$")
    message(FATAL_ERROR "OS_LAB_OPT_LEVEL must be a single GCC -O level")
endif()
if(OS_EXTENDED_IMAGE)
    set(OS_LAB_EXTENDED_IMAGE ON)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS True)

# If we are already on aarch64, there is no need to cross-compile.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
    set(aarch64_prefix "")
    set(aarch64_gdb "gdb")
else()
    set(aarch64_prefix "aarch64-linux-gnu-")
    set(aarch64_gdb "gdb-multiarch")
endif()

set(aarch64_gcc "${aarch64_prefix}gcc")
set(aarch64_ld "${aarch64_prefix}ld")
set(aarch64_objdump "${aarch64_prefix}objdump")
set(aarch64_objcopy "${aarch64_prefix}objcopy")
set(aarch64_qemu "qemu-system-aarch64")

add_subdirectory(src)
add_subdirectory(boot)

get_property(kernel_elf GLOBAL PROPERTY kernel_elf_path)
get_property(kernel_image GLOBAL PROPERTY kernel_image_path)
get_property(sd_image GLOBAL PROPERTY sd_image_path)

set(qemu_flags
    -machine virt,gic-version=3
    -cpu cortex-a72
    -smp 4
    -m 4096
    -display none
    -monitor none
    -serial stdio
    -global virtio-mmio.force-legacy=false
    -drive file=${sd_image},if=none,format=raw,id=d0
    -device virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0
    -kernel "${kernel_elf}")

add_custom_target(qemu
    COMMAND ${aarch64_qemu} ${qemu_flags} -gdb tcp::1234
    DEPENDS image)
add_custom_target(qemu-debug
    COMMAND ${aarch64_qemu} ${qemu_flags} -gdb tcp::1234 -S
    DEPENDS image)
add_custom_target(debug
    COMMAND ${aarch64_gdb} --nx --quiet
            -ex "set architecture aarch64"
            -ex "file ${kernel_elf}"
            -ex "target remote localhost:1234"
    DEPENDS kernel)

# musl is vendored; source-relative paths make out-of-tree builds independent
# of the caller's current working directory.
set(MUSL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/musl")
set(LIBC_SPEC_OUT "${CMAKE_CURRENT_BINARY_DIR}/musl-gcc.specs")

if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
    add_custom_target(init_libc
        COMMAND ${CMAKE_COMMAND} -E chdir "${MUSL_DIR}" ./configure
        VERBATIM)
else()
    add_custom_target(init_libc
        COMMAND ${CMAKE_COMMAND} -E env "CROSS_COMPILE=${aarch64_prefix}"
            ${CMAKE_COMMAND} -E chdir "${MUSL_DIR}"
            ./configure --target=aarch64
        VERBATIM)
endif()

set(LIBC_SPEC "${MUSL_DIR}/lib/musl-gcc.specs")
add_custom_target(libc
    COMMAND make -C "${MUSL_DIR}" -j12
    COMMAND sed -e "s|[[:cntrl:]]$||" -e "s|/usr/local/musl|${MUSL_DIR}|g"
        "${LIBC_SPEC}" > "${LIBC_SPEC_OUT}"
    DEPENDS init_libc
    VERBATIM)
