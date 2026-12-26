set(CMAKE_C_STANDARD 11)

option(OS_LAB_PROC_TESTS
       "Include extended process/Exec guest probes in the generated filesystem image"
       OFF)

set(CMAKE_C_COMPILER ${aarch64_gcc})
set(CMAKE_ASM_COMPILER ${aarch64_gcc})

include_directories(${CMAKE_CURRENT_SOURCE_DIR})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../musl/obj/include)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../musl/include)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../musl/arch/aarch64)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../musl/arch/generic)

set(compiler_warnings "-Werror -Wall -Wextra")
include(CheckCCompilerFlag)
check_c_compiler_flag("-mno-outline-atomics" HAS_NO_OUTLINE_ATOMICS)
set(outline_atomics_flag "")
if(HAS_NO_OUTLINE_ATOMICS)
    set(outline_atomics_flag "-mno-outline-atomics")
endif()
set(compiler_flags "${compiler_warnings} \
    -fno-pie -fno-pic -fno-stack-protector \
    -fno-zero-initialized-in-bss \
    ${OS_LAB_OPT_LEVEL} -g -static -fno-builtin -nostdlib -nostdinc -ffreestanding -nostartfiles \
    -Wl,--whole-archive \
    -mgeneral-regs-only \
    -MMD -MP \
    -mlittle-endian -mcmodel=small ${outline_atomics_flag} \
    -mcpu=cortex-a72+nofp -mtune=cortex-a72 -DUSE_ARMVIRT -Wno-error=unused-parameter")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${compiler_flags}")
set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} ${compiler_flags}")

set(linker_script "${CMAKE_CURRENT_SOURCE_DIR}/linker.ld")
set(LINK_DEPENDS "${LINK_DEPENDS} ${linker_script}")

# "--build-id=none": remove ".note.gnu.build-id" section.
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} \
    -T ${linker_script} \
    -Wl,--build-id=none")

# Gate selection is consumed by core.c in the kernelx static library, not only
# by the final executable's main.c. Apply it to every source in this tree.
add_definitions(-DOS_LAB_GATE=${OS_LAB_GATE})
if(OS_LAB_FAULT_INJECTION)
    add_definitions(-DOS_LAB_FAULT_INJECTION=1)
endif()

add_subdirectory(aarch64)
add_subdirectory(common)
add_subdirectory(kernel)
add_subdirectory(driver)
add_subdirectory(user)
add_subdirectory(test)
add_subdirectory(fs)

set(kernel_name kernel8)
add_executable(${kernel_name}.elf main.c start.S)
target_compile_definitions(${kernel_name}.elf PRIVATE OS_LAB_GATE=${OS_LAB_GATE})
target_link_libraries(${kernel_name}.elf test kernelx user driver fs common aarch64)

set(kernel_prefix "${CMAKE_CURRENT_BINARY_DIR}/${kernel_name}")
set(kernel_elf "${kernel_prefix}.elf")
set(kernel_asm "${kernel_prefix}.asm")
set(kernel_hdr "${kernel_prefix}.hdr")
set(kernel_img "${kernel_prefix}.img")

add_custom_command(
    OUTPUT ${kernel_asm}
    COMMAND ${aarch64_objdump} -S -d ${kernel_elf} > ${kernel_asm}
    DEPENDS ${kernel_elf})

add_custom_command(
    OUTPUT ${kernel_hdr}
    COMMAND ${aarch64_objdump} -x ${kernel_elf} > ${kernel_hdr}
    DEPENDS ${kernel_elf})

add_custom_command(
    OUTPUT ${kernel_img}
    COMMAND ${aarch64_objcopy} -O binary ${kernel_elf} ${kernel_img}
    DEPENDS ${kernel_elf})

add_custom_target(kernel ALL DEPENDS ${kernel_asm} ${kernel_hdr} ${kernel_img})

set_property(GLOBAL PROPERTY kernel_elf_path ${kernel_elf})
set_property(GLOBAL PROPERTY kernel_image_path ${kernel_img})
