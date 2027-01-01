function(cartvm_add_test_program name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE cartvm)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(${name} PRIVATE ${CARTVM_WARNINGS})
    set_target_properties(${name} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
endfunction()

cartvm_add_test_program(test_unit test_unit.c)
add_test(NAME unit COMMAND test_unit)
cartvm_add_test_program(test_random test_random.c slices.c)
add_test(NAME random COMMAND test_random)
cartvm_add_test_program(test_fuzz fuzz_cartvm.c slices.c)
add_test(NAME fuzz COMMAND test_fuzz)
if(CARTVM_RVC)
    cartvm_add_test_program(test_rvc test_rvc.c)
    add_test(NAME rvc COMMAND test_rvc)
endif()

if(CARTVM_FUZZER)
    cartvm_add_test_program(cartvm_fuzzer fuzz_cartvm.c slices.c ${PROJECT_SOURCE_DIR}/src/cartvm.c)
    target_compile_definitions(cartvm_fuzzer PRIVATE CARTVM_LIBFUZZER)
    target_compile_options(cartvm_fuzzer PRIVATE -fsanitize=fuzzer)
    target_link_options(cartvm_fuzzer PRIVATE -fsanitize=fuzzer)
endif()

# Everything below runs code from a RISC-V compiler.
if(NOT CARTVM_RISCV_CC)
    message(STATUS "cartvm: CARTVM_RISCV_CC is not set, skipping riscv-tests and compiled guests")
    return()
endif()

string(REGEX REPLACE "gcc$" "objcopy" CARTVM_RISCV_OBJCOPY "${CARTVM_RISCV_CC}")
set(GUEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/guest)
set(GUEST_LD ${GUEST_DIR}/guest.ld)

# Ask for each libgcc by path. GCC falls back to another variant when it has none
# for -march, and for rv32im that can be one full of compressed instructions.
function(cartvm_find_libgcc arch pattern)
    foreach(march ${arch} rv32i rv32i_zicsr_zifencei rv32imc_zicsr_zifencei rv32imac)
        execute_process(
            COMMAND ${CARTVM_RISCV_CC} -march=${march} -mabi=ilp32 -print-libgcc-file-name
            OUTPUT_VARIABLE path OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(path MATCHES "/${pattern}(_z[a-z_]*)?/ilp32/libgcc\\.a$" AND EXISTS "${path}")
            set(CARTVM_LIBGCC_${arch} "${path}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "${CARTVM_RISCV_CC} has no libgcc usable for ${arch}")
endfunction()
cartvm_find_libgcc(rv32im "rv32im?")
cartvm_find_libgcc(rv32imc "rv32ima?c")

# cartvm_add_image(<name> ARCH <arch> SOURCES <file>... [OPTIONS <flag>...] [DEPENDS <file>...])
# builds <name>.ro.bin and <name>.rw.bin.
function(cartvm_add_image name)
    cmake_parse_arguments(IMG "" "ARCH" "SOURCES;OPTIONS;DEPENDS" ${ARGN})
    set(out ${CMAKE_CURRENT_BINARY_DIR}/${name})
    add_custom_command(
        OUTPUT ${out}.ro.bin ${out}.rw.bin
        COMMAND ${CARTVM_RISCV_CC} -march=${IMG_ARCH} -mabi=ilp32 -ffreestanding -nostdlib
                -nostartfiles -static -mno-relax -T ${GUEST_LD} ${IMG_OPTIONS} ${IMG_SOURCES}
                ${CARTVM_LIBGCC_${IMG_ARCH}} -o ${out}.elf
        COMMAND ${CARTVM_RISCV_OBJCOPY} -O binary -j .ro ${out}.elf ${out}.ro.bin
        COMMAND ${CARTVM_RISCV_OBJCOPY} -O binary -j .rw ${out}.elf ${out}.rw.bin
        DEPENDS ${IMG_SOURCES} ${IMG_DEPENDS} ${GUEST_LD}
        VERBATIM)
    set_property(GLOBAL APPEND PROPERTY CARTVM_IMAGES ${out}.ro.bin)
endfunction()

cartvm_add_test_program(run_image run_image.c guest/workload.c)

# The same C program as host code, and as guest code built four ways.
set(workload_sources ${GUEST_DIR}/start.S ${GUEST_DIR}/guest.c ${GUEST_DIR}/workload.c)
set(arches rv32im)
if(CARTVM_RVC)
    list(APPEND arches rv32imc)
endif()
set(workloads "")
foreach(arch ${arches})
    foreach(opt Os O2)
        cartvm_add_image(workload-${arch}-${opt} ARCH ${arch} SOURCES ${workload_sources}
            OPTIONS -${opt} DEPENDS ${GUEST_DIR}/workload.h)
        list(APPEND workloads ${CMAKE_CURRENT_BINARY_DIR}/workload-${arch}-${opt})
    endforeach()
endforeach()
add_test(NAME workload COMMAND run_image workload ${workloads})

# cartvm executing cartvm. The instruction counts also give the host cost per
# guest instruction on a RISC-V host.
list(GET arches -1 arch)
set(inner ${CMAKE_CURRENT_BINARY_DIR}/workload-${arch}-Os)
cartvm_add_image(nested-${arch} ARCH ${arch}
    SOURCES ${GUEST_DIR}/start.S ${GUEST_DIR}/guest.c ${PROJECT_SOURCE_DIR}/src/cartvm.c
    OPTIONS -O2 -fno-tree-loop-distribute-patterns -I${PROJECT_SOURCE_DIR}/include
            "-DCARTVM_NESTED=\"${inner}\"" -DCVM_ENABLE_RVC=$<BOOL:${CARTVM_RVC}>
    DEPENDS ${inner}.ro.bin ${inner}.rw.bin ${PROJECT_SOURCE_DIR}/include/cartvm.h)
add_test(NAME nested COMMAND run_image workload ${inner} ${CMAKE_CURRENT_BINARY_DIR}/nested-${arch})

if(CARTVM_RISCV_TESTS)
    set(isa ${CARTVM_RISCV_TESTS}/isa)
    set(suites rv32ui rv32um)
    if(CARTVM_RVC)
        list(APPEND suites rv32uc)
    endif()
    foreach(suite ${suites})
        file(GLOB sources CONFIGURE_DEPENDS ${isa}/${suite}/*.S)
        # fence_i.S modifies code, which cartvm rules out by design.
        list(FILTER sources EXCLUDE REGEX "/fence_i\\.S$")
        if(NOT sources)
            message(FATAL_ERROR "No ${suite} tests in CARTVM_RISCV_TESTS='${CARTVM_RISCV_TESTS}'")
        endif()
        set(images "")
        foreach(source ${sources})
            get_filename_component(test ${source} NAME_WE)
            if(suite STREQUAL "rv32uc")
                # See RVTEST_DATA_BEGIN in riscv/riscv_test.h.
                file(READ ${isa}/rv64uc/${test}.S text)
                string(REGEX REPLACE "(la (a1|sp), )data\n" "\\1rw_data\n" text "${text}")
                set(source ${CMAKE_CURRENT_BINARY_DIR}/${suite}-${test}.S)
                file(WRITE ${source} "${text}")
            endif()
            cartvm_add_image(${suite}-${test} ARCH rv32im SOURCES ${source}
                OPTIONS -I${CMAKE_CURRENT_SOURCE_DIR}/riscv -I${isa}/macros/scalar
                DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/riscv/riscv_test.h)
            list(APPEND images ${CMAKE_CURRENT_BINARY_DIR}/${suite}-${test})
        endforeach()
        add_test(NAME ${suite} COMMAND run_image riscv ${images})
    endforeach()
endif()

get_property(images GLOBAL PROPERTY CARTVM_IMAGES)
add_custom_target(cartvm_images ALL DEPENDS ${images})
