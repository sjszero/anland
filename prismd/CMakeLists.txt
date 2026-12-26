# Called by the Android consumer. Keep the DSP payload inside the executable:
# AGP must never strip it or mistake a Hexagon ELF for an arm64 JNI library.
enable_language(ASM)
set(PRISM_SKEL "${CMAKE_CURRENT_BINARY_DIR}/libprism_skel.so.bin")
add_custom_command(OUTPUT "${PRISM_SKEL}"
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/dsp/build.sh" "${PRISM_SKEL}"
    DEPENDS dsp/build.sh dsp/flow.c prism.h VERBATIM)
configure_file(embed.S.in embed.S @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/embed.S" PROPERTIES OBJECT_DEPENDS "${PRISM_SKEL}")
add_executable(prismd server.c fastrpc.c android.c "${CMAKE_CURRENT_BINARY_DIR}/embed.S")
set_target_properties(prismd PROPERTIES PREFIX "lib" SUFFIX ".so")
target_compile_options(prismd PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(prismd dl)
