cmake_minimum_required(VERSION 3.19...4.3)

if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.0)
	set(CMAKE_POLICY_VERSION_MINIMUM 3.10 CACHE STRING "Minimum policy version for bundled dependencies")
endif()

get_property(KYTY_GENERATOR_IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT KYTY_GENERATOR_IS_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build" FORCE)
	set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

project(Kyty)

find_program(SCCACHE_PROGRAM sccache)
find_program(CCACHE_PROGRAM ccache)

foreach(lang IN ITEMS C CXX)
    # An explicitly empty launcher disables caching for this language.
    if(NOT DEFINED CMAKE_${lang}_COMPILER_LAUNCHER)
        if(SCCACHE_PROGRAM)
            set(CMAKE_${lang}_COMPILER_LAUNCHER "${SCCACHE_PROGRAM}")
            message(STATUS "sccache enabled for ${lang}: ${SCCACHE_PROGRAM}")
        elseif(CCACHE_PROGRAM)
            set(CMAKE_${lang}_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
            message(STATUS "ccache enabled for ${lang}: ${CCACHE_PROGRAM}")
        endif()
    endif()
endforeach()

set(KYTY_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(KYTY_TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests")
set(KYTY_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty")

if(CMAKE_SYSTEM_NAME MATCHES ".*Linux")
	set(LINUX TRUE)
endif()

# Android (NDK, bionic) rides the POSIX/Linux code paths and is additionally
# flagged with KYTY_ANDROID for the few places that need libc/NDK specifics.
if(ANDROID)
	set(LINUX TRUE)
	set(KYTY_ANDROID TRUE)
	add_compile_definitions(KYTY_ANDROID=1)
	# The NDK's libc++ hides std::jthread and std::stop_token (used by the schedulers and
	# worker threads) behind its experimental switch; the desktop standard libraries ship them.
	add_compile_definitions(_LIBCPP_ENABLE_EXPERIMENTAL)
	# libmain.so is a shared library: every static archive linked into it must be PIC.
	set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if (NOT (WIN32 OR LINUX OR APPLE))
    message(FATAL_ERROR "only Windows, Linux, macOS and Android builds are supported")
endif()

if(WIN32)
	# Prevent Windows headers from defining min/max macros in all targets.
	add_compile_definitions(NOMINMAX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include("${KYTY_SOURCE_DIR}/utils.cmake")
include(CTest)

option(KYTY_ENABLE_CLANG_TIDY "Run clang-tidy checks during builds" OFF)

set(KYTY_BUILD_ORIGIN "Source" CACHE STRING "Build provenance shown in diagnostics")
set_property(CACHE KYTY_BUILD_ORIGIN PROPERTY STRINGS Source Official Fork)
if(NOT KYTY_BUILD_ORIGIN STREQUAL "Source" AND NOT KYTY_BUILD_ORIGIN STREQUAL "Official" AND
   NOT KYTY_BUILD_ORIGIN STREQUAL "Fork")
	message(FATAL_ERROR "KYTY_BUILD_ORIGIN must be Source, Official, or Fork")
endif()

set(KYTY_RELEASE_TAG "" CACHE STRING "Release tag embedded in official builds")
set(KYTY_BUILD_REPOSITORY "" CACHE STRING "GitHub repository embedded in fork builds")
set(KYTY_OFFICIAL_BUILD OFF)
set(KYTY_FORK_BUILD OFF)
if(KYTY_BUILD_ORIGIN STREQUAL "Official")
	if(KYTY_RELEASE_TAG STREQUAL "")
		message(FATAL_ERROR "Official builds require KYTY_RELEASE_TAG")
	endif()
	set(KYTY_OFFICIAL_BUILD ON)
elseif(KYTY_BUILD_ORIGIN STREQUAL "Fork")
	if(KYTY_BUILD_REPOSITORY STREQUAL "")
		message(FATAL_ERROR "Fork builds require KYTY_BUILD_REPOSITORY")
	endif()
	set(KYTY_FORK_BUILD ON)
endif()

set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)

include(TestBigEndian)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
	message(FATAL_ERROR "only 64-bit builds are supported")
endif()

test_big_endian(BIG_ENDIAN)
if(BIG_ENDIAN)
	set(KYTY_ENDIAN KYTY_ENDIAN_BIG)
else()
	set(KYTY_ENDIAN KYTY_ENDIAN_LITTLE)
endif()

if(CMAKE_BUILD_TYPE MATCHES Debug)
	set(KYTY_BUILD KYTY_BUILD_DEBUG)
else()
	set(KYTY_BUILD KYTY_BUILD_RELEASE)
endif()

if(LINUX OR APPLE)
	# macOS rides the POSIX/Linux code paths until it gets a dedicated platform
	set(KYTY_PLATFORM KYTY_PLATFORM_LINUX)
else()
	set(KYTY_PLATFORM KYTY_PLATFORM_WINDOWS)
endif()

set(CLANG FALSE)
set(GCC FALSE)
set(KYTY_CLANG_CL FALSE)
get_filename_component(KYTY_CXX_COMPILER_NAME "${CMAKE_CXX_COMPILER}" NAME_WE)
string(TOLOWER "${KYTY_CXX_COMPILER_NAME}" KYTY_CXX_COMPILER_NAME)

if(CMAKE_CXX_COMPILER_ID MATCHES "^(Apple)?Clang$")
	set(CLANG TRUE)
	set(KYTY_COMPILER CLANG)
	if(WIN32 AND KYTY_CXX_COMPILER_NAME STREQUAL "clang-cl")
		set(KYTY_CLANG_CL TRUE)
		set(KYTY_LINKER LLD_LINK)
	elseif(APPLE)
		set(KYTY_LINKER LD64) # Apple's default linker; lld flags don't apply
	else()
		set(KYTY_LINKER LLD)
	endif()
	if ((CMAKE_AR MATCHES "llvm") AND (CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12.0.0) AND (CMAKE_CXX_COMPILER MATCHES "winlibs"))
		string(REPLACE "llvm-ar.exe" "ar.exe" CMAKE_AR ${CMAKE_AR}) # llvm-ar.exe 11.0.0 from winlibs is broken
	endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
	set(GCC TRUE)
	set(KYTY_COMPILER GCC)
	set(KYTY_LINKER LD)
else()
	message(FATAL_ERROR "only Clang and GCC are supported; found ${CMAKE_CXX_COMPILER_ID}")
endif()

set(KYTY_PROJECT_NAME "Emulator" CACHE STRING "Project name suffix")

string(TOLOWER ${KYTY_COMPILER} KYTY_COMPILER_ID)
string(TOLOWER ${KYTY_LINKER} KYTY_LINKER_ID)

if (CLANG AND (KYTY_LINKER STREQUAL LLD))
	set(KYTY_LD_OPTIONS "-fuse-ld=lld")
endif()

if (KYTY_LINKER STREQUAL LD AND NOT LINUX)
	set(KYTY_LD_OPTIONS "-Wl,--image-base=0x100000000000")
endif()

project(Kyty${KYTY_PROJECT_NAME}${CMAKE_BUILD_TYPE}${KYTY_COMPILER} VERSION 0.3.0)

include_directories(
	${KYTY_THIRD_PARTY_DIR}/gtest/include
	${KYTY_THIRD_PARTY_DIR}/gtest
	${KYTY_THIRD_PARTY_DIR}/fmt/include
	${KYTY_THIRD_PARTY_DIR}/magic_enum/include/magic_enum
	${PROJECT_BINARY_DIR}
	${KYTY_SOURCE_DIR}
)

set(KYTY_VERSION "${PROJECT_VERSION}")

configure_file(
  ${KYTY_SOURCE_DIR}/cmake_config.h.in
  ${PROJECT_BINARY_DIR}/cmake_config.h
  )

find_package(Git)

add_custom_target(KytyGitVersion
	COMMAND ${CMAKE_COMMAND}
		-D INPUT_FILE=${KYTY_SOURCE_DIR}/kytyGitVersion.h.in
		-D OUTPUT_FILE=${PROJECT_BINARY_DIR}/kytyGitVersion.h
		-D GIT_EXECUTABLE=${GIT_EXECUTABLE}
		-D GIT_WORKING_DIRECTORY=${CMAKE_CURRENT_SOURCE_DIR}
		-P ${KYTY_SOURCE_DIR}/generate_version.cmake
	BYPRODUCTS ${PROJECT_BINARY_DIR}/kytyGitVersion.h
	COMMENT "Generate kytyGitVersion.h"
)

add_library(kyty_git_version INTERFACE)
add_dependencies(kyty_git_version KytyGitVersion)

if (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12.0.0)
	list(APPEND KYTY_IWYU
		kyty_emulator
		common
		#launcher
	)
	list(APPEND KYTY_CLANG_TIDY
		kyty_emulator
		#common
		launcher
	)
endif()

option(KYTY_BUILD_LAUNCHER "Build Qt launcher" ON)

config_compiler_and_linker()

add_subdirectory("${KYTY_THIRD_PARTY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/3rdparty")
add_subdirectory("${KYTY_SOURCE_DIR}/common" "${CMAKE_CURRENT_BINARY_DIR}/common")

file(GLOB kyty_emulator_src CONFIGURE_DEPENDS
	"${KYTY_SOURCE_DIR}/libs/*.cpp"
	"${KYTY_SOURCE_DIR}/libs/*.h"
	"${KYTY_SOURCE_DIR}/graphics/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/*.h"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/*.h"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/command_processor/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/command_processor/*.h"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/*.h"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/*.h"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/cache/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/cache/*.h"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/image/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/image/*.h"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/cfg/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/cfg/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/decode/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/decode/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/translate/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/translate/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/backend/spirv/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/backend/spirv/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/opcodes/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/opcodes/*.h"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/opcodes/*.inc"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/*.h"
	"${KYTY_SOURCE_DIR}/graphics/presentation/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/presentation/*.h"
	"${KYTY_SOURCE_DIR}/graphics/presentation/window/*.cpp"
	"${KYTY_SOURCE_DIR}/graphics/presentation/window/*.h"
	"${KYTY_SOURCE_DIR}/kernel/*.cpp"
	"${KYTY_SOURCE_DIR}/kernel/*.h"
	"${KYTY_SOURCE_DIR}/loader/*.cpp"
	"${KYTY_SOURCE_DIR}/loader/*.h"
)

find_program(KYTY_GLSLANG_VALIDATOR NAMES glslangValidator glslang REQUIRED)
set(gpu_tiler_shader_dir "${KYTY_SOURCE_DIR}/graphics/host_gpu/shaders")
set(gpu_tiler_generated_dir "${PROJECT_BINARY_DIR}/gpu_tiler_shaders")
set(gpu_tiler_shader_names
	standard256
	standard4
	standard4_3d
	standard64
	standard64_3d
	prt
	prt_3d
	render_target
	depth
	promote_d16
	demote_d16
	color_transform
)
file(GLOB gpu_tiler_shader_includes CONFIGURE_DEPENDS "${gpu_tiler_shader_dir}/gpu_tiler_*.inc")
foreach(shader_name IN LISTS gpu_tiler_shader_names)
	set(shader_source "${gpu_tiler_shader_dir}/gpu_tiler_${shader_name}.comp")
	set(shader_spv "${gpu_tiler_generated_dir}/gpu_tiler_${shader_name}.spv")
	set(shader_header "${gpu_tiler_generated_dir}/gpu_tiler_${shader_name}_spv.h")
	string(TOUPPER "GPU_TILER_${shader_name}_SPV" shader_symbol)
	add_custom_command(
		OUTPUT "${shader_header}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${gpu_tiler_generated_dir}"
		COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os
		        "-I${gpu_tiler_shader_dir}" -o "${shader_spv}" "${shader_source}"
		COMMAND ${CMAKE_COMMAND} -DINPUT=${shader_spv} -DOUTPUT=${shader_header}
		        -DSYMBOL=${shader_symbol} -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
		DEPENDS "${shader_source}" ${gpu_tiler_shader_includes}
		VERBATIM
	)
	list(APPEND gpu_tiler_shader_headers "${shader_header}")
endforeach()

set(fault_buffer_shader_source "${gpu_tiler_shader_dir}/fault_buffer_process.comp")
set(fault_buffer_shader_spv "${gpu_tiler_generated_dir}/fault_buffer_process.spv")
set(fault_buffer_shader_header "${gpu_tiler_generated_dir}/fault_buffer_process_spv.h")
add_custom_command(
	OUTPUT "${fault_buffer_shader_header}"
	COMMAND ${CMAKE_COMMAND} -E make_directory "${gpu_tiler_generated_dir}"
	COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os
	        -DCACHING_PAGEBITS=14 -DMAX_PAGE_FAULTS=1024
	        -o "${fault_buffer_shader_spv}" "${fault_buffer_shader_source}"
	COMMAND ${CMAKE_COMMAND} -DINPUT=${fault_buffer_shader_spv} -DOUTPUT=${fault_buffer_shader_header}
	        -DSYMBOL=FAULT_BUFFER_PROCESS_SPV -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
	DEPENDS "${fault_buffer_shader_source}"
	VERBATIM
)
set(indirect_fixup_shader_source "${gpu_tiler_shader_dir}/indirect_draw_fixup.comp")
set(indirect_fixup_shader_spv "${gpu_tiler_generated_dir}/indirect_draw_fixup.spv")
set(indirect_fixup_shader_header "${gpu_tiler_generated_dir}/indirect_draw_fixup_spv.h")
add_custom_command(
	OUTPUT "${indirect_fixup_shader_header}"
	COMMAND ${CMAKE_COMMAND} -E make_directory "${gpu_tiler_generated_dir}"
	COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os
	        -o "${indirect_fixup_shader_spv}" "${indirect_fixup_shader_source}"
	COMMAND ${CMAKE_COMMAND} -DINPUT=${indirect_fixup_shader_spv} -DOUTPUT=${indirect_fixup_shader_header}
	        -DSYMBOL=INDIRECT_DRAW_FIXUP_SPV -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
	DEPENDS "${indirect_fixup_shader_source}"
	VERBATIM
)
list(APPEND kyty_emulator_src "${indirect_fixup_shader_header}")
list(APPEND kyty_emulator_src "${fault_buffer_shader_header}")
list(APPEND kyty_emulator_src ${gpu_tiler_shader_headers})

set(gpu_blit_generated_dir "${PROJECT_BINARY_DIR}/gpu_blit_shaders")
function(add_gpu_blit_shader shader_name shader_file)
	set(shader_source "${gpu_tiler_shader_dir}/${shader_file}")
	set(shader_spv "${gpu_blit_generated_dir}/${shader_name}.spv")
	set(shader_header "${gpu_blit_generated_dir}/${shader_name}_spv.h")
	string(TOUPPER "${shader_name}_SPV" shader_symbol)
	add_custom_command(
		OUTPUT "${shader_header}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${gpu_blit_generated_dir}"
		COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os ${ARGN}
		        "-I${gpu_tiler_shader_dir}" -o "${shader_spv}" "${shader_source}"
		COMMAND ${CMAKE_COMMAND} -DINPUT=${shader_spv} -DOUTPUT=${shader_header}
		        -DSYMBOL=${shader_symbol} -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
		DEPENDS "${shader_source}"
		VERBATIM
	)
	set(gpu_blit_shader_headers ${gpu_blit_shader_headers} "${shader_header}" PARENT_SCOPE)
endfunction()
add_gpu_blit_shader(gpu_blit_fs_triangle gpu_blit_fs_triangle.vert)
add_gpu_blit_shader(gpu_blit_color_to_ms_depth gpu_blit_color_to_ms_depth.frag)
add_gpu_blit_shader(gpu_video_out_overlay gpu_video_out_overlay.frag)
add_gpu_blit_shader(gpu_imgui_hdr gpu_video_out_overlay.frag -DIMGUI_HDR=1)
add_gpu_blit_shader(gpu_clock_probe gpu_clock_probe.comp)
add_gpu_blit_shader(gpu_ftz_probe gpu_ftz_probe.comp)
list(APPEND kyty_emulator_src ${gpu_blit_shader_headers})

# Presentation post-processing (PostProcessor): FSR 1 / Snapdragon GSR upscalers, RCAS sharpening,
# SMAA and the post-fx chain. Fullscreen fragment passes drawn with gpu_blit_fs_triangle.vert.
set(post_process_generated_dir "${PROJECT_BINARY_DIR}/post_process_shaders")
file(GLOB post_process_shader_includes CONFIGURE_DEPENDS "${gpu_tiler_shader_dir}/pp_*.glsl")
list(APPEND post_process_shader_includes
	"${KYTY_THIRD_PARTY_DIR}/fidelityfx-fsr/ffx_a.h"
	"${KYTY_THIRD_PARTY_DIR}/fidelityfx-fsr/ffx_fsr1.h"
	"${KYTY_THIRD_PARTY_DIR}/smaa/SMAA.hlsl"
)
# kyty_post_process_shader(<symbol stem> <source> [glslang options...])
macro(kyty_post_process_shader shader_name shader_source)
	set(shader_spv "${post_process_generated_dir}/${shader_name}.spv")
	set(shader_header "${post_process_generated_dir}/${shader_name}_spv.h")
	string(TOUPPER "${shader_name}_SPV" shader_symbol)
	add_custom_command(
		OUTPUT "${shader_header}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${post_process_generated_dir}"
		COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os ${ARGN}
		        "-I${gpu_tiler_shader_dir}" "-I${KYTY_THIRD_PARTY_DIR}/fidelityfx-fsr"
		        "-I${KYTY_THIRD_PARTY_DIR}/smaa" -o "${shader_spv}" "${shader_source}"
		COMMAND ${CMAKE_COMMAND} -DINPUT=${shader_spv} -DOUTPUT=${shader_header}
		        -DSYMBOL=${shader_symbol} -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
		DEPENDS "${shader_source}" ${post_process_shader_includes}
		VERBATIM
	)
	list(APPEND post_process_shader_headers "${shader_header}")
endmacro()
foreach(shader_name IN ITEMS fsr_easu fsr_rcas smaa_edges smaa_weights smaa_blend)
	kyty_post_process_shader(pp_${shader_name} "${gpu_tiler_shader_dir}/pp_${shader_name}.frag")
endforeach()
kyty_post_process_shader(pp_sgsr1 "${KYTY_THIRD_PARTY_DIR}/snapdragon-gsr/sgsr1_capy.frag")
foreach(shader_name IN ITEMS sharpen bloom blur crt scanlines vignette chroma grain grade filmic
                              levels split deband denoise cartoon cel lens pixelate mono)
	kyty_post_process_shader(pp_fx_${shader_name} "${gpu_tiler_shader_dir}/pp_fx_${shader_name}.frag")
endforeach()
list(APPEND kyty_emulator_src ${post_process_shader_headers})

# CapyPS5 Framegen (presentation): motion search and interpolation between presented guest frames.
# Ported from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0). Compute passes; see frameGen.h.
set(frame_gen_generated_dir "${PROJECT_BINARY_DIR}/frame_gen_shaders")
foreach(shader_name IN ITEMS luma search median project still generate)
	set(shader_source "${gpu_tiler_shader_dir}/frame_gen_${shader_name}.comp")
	set(shader_spv "${frame_gen_generated_dir}/frame_gen_${shader_name}.spv")
	set(shader_header "${frame_gen_generated_dir}/frame_gen_${shader_name}_spv.h")
	string(TOUPPER "FRAME_GEN_${shader_name}_SPV" shader_symbol)
	add_custom_command(
		OUTPUT "${shader_header}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${frame_gen_generated_dir}"
		COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os
		        -o "${shader_spv}" "${shader_source}"
		COMMAND ${CMAKE_COMMAND} -DINPUT=${shader_spv} -DOUTPUT=${shader_header}
		        -DSYMBOL=${shader_symbol} -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
		DEPENDS "${shader_source}"
		VERBATIM
	)
	list(APPEND frame_gen_shader_headers "${shader_header}")
endforeach()
list(APPEND kyty_emulator_src ${frame_gen_shader_headers})

list(APPEND kyty_emulator_src
	"${KYTY_SOURCE_DIR}/emulator.h"
	"${KYTY_SOURCE_DIR}/emulator.cpp"
)
list(REMOVE_DUPLICATES kyty_emulator_src)

if (KYTY_CLANG_CL)
	set_source_files_properties(${kyty_emulator_src} PROPERTIES COMPILE_FLAGS "-Wno-pragma-pack -Wno-deprecated-declarations -D_TIMESPEC_DEFINED")
endif()

# Android ships SDL as libSDL3.so next to libmain.so, which is what SDLActivity
# loads by default; desktop links SDL statically into the executable.
if(KYTY_ANDROID)
	set(KYTY_SDL3_LIBRARY SDL3::SDL3-shared)
else()
	set(KYTY_SDL3_LIBRARY SDL3::SDL3-static)
endif()

set(kyty_emulator_link_libraries common Vulkan::Headers spirv-tools-opt spirv-tools ${KYTY_SDL3_LIBRARY} imgui xxhash FFmpeg::ffmpeg fmt::fmt nlohmann_json::nlohmann_json LibAtrac9 kyty_git_version Zydis::Zydis xbyak::xbyak opus)

# Guest CPU backend: FEXCore on ARM64 hosts (adds kyty_guest_cpu to kyty_emulator_link_libraries).
include("${KYTY_SOURCE_DIR}/cpu/fex.cmake")

# Linux system libraries.
if(LINUX)
	find_package(Threads REQUIRED)
	list(APPEND kyty_emulator_link_libraries m ${CMAKE_DL_LIBS} Threads::Threads)
endif()

if(KYTY_ANDROID)
	list(APPEND kyty_emulator_link_libraries log android adrenotools)
	# Loaded at runtime from nativeLibraryDir by adrenotools_open_libvulkan (--gpu-driver).
	set(KYTY_ADRENOTOOLS_HOOKS hook_impl main_hook file_redirect_hook gsl_alloc_hook)
endif()

set(inc_headers
	${KYTY_SOURCE_DIR}
	${KYTY_THIRD_PARTY_DIR}/VulkanMemoryAllocator/include
	${KYTY_THIRD_PARTY_DIR}/SPIRV-Tools/include
	${KYTY_THIRD_PARTY_DIR}/SPIRV-Headers/include
	${KYTY_THIRD_PARTY_DIR}/fmt/include
	${KYTY_THIRD_PARTY_DIR}/xxhash
	${KYTY_THIRD_PARTY_DIR}/smaa
	${KYTY_THIRD_PARTY_DIR}/cpuinfo/include
	${KYTY_THIRD_PARTY_DIR}/renderdoc
	${KYTY_THIRD_PARTY_DIR}/stb
)

if (KYTY_CLANG_CL)
	list(APPEND kyty_emulator_link_libraries winpthread)
	list(APPEND inc_headers
		${KYTY_THIRD_PARTY_DIR}/winpthread/include
	)
endif()

list(APPEND check_headers
	${KYTY_SOURCE_DIR}
)

function(add_kyty_full_emulator_test target source)
	add_executable(${target} EXCLUDE_FROM_ALL ${source} ${kyty_emulator_src})
	target_link_libraries(${target} ${kyty_emulator_link_libraries})
	target_include_directories(${target} PRIVATE ${inc_headers})
	if (WIN32)
		target_link_libraries(${target} iphlpapi)
	endif()
	if (KYTY_CLANG_CL)
		target_link_libraries(${target} onecore)
		add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${KYTY_THIRD_PARTY_DIR}/winpthread/bin/libwinpthread-1.dll" $<TARGET_FILE_DIR:${target}>/libwinpthread-1.dll)
	endif()
	# The macOS x86_64 guest address space needs its .zerofill segments anchored
	# by linker flags, or the kernel kills the binary on load (posix_spawn EIO).
	configure_macos_guest_address_space(${target})
endfunction()

function(configure_macos_guest_address_space target)
	if(APPLE AND (CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64" OR
			(NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")))
		target_sources(${target} PRIVATE "${KYTY_SOURCE_DIR}/kernel/macosGuestAddressSpace.cpp")
		target_compile_definitions(${target} PRIVATE KYTY_LINKED_GUEST_ADDRESS_SPACE=1)
		target_link_options(${target} PRIVATE
			-Wl,-ld_classic,-no_pie,-no_fixup_chains,-no_huge,-pagezero_size,0x40000,-segaddr,SYSTEM_MANAGED,0x40000,-segaddr,SYSTEM_RESERVED,0x7ffffc000,-segaddr,USER_AREA,0x7000000000,-image_base,0x700000000000)
	endif()
endfunction()

add_kyty_full_emulator_test(shader_cfg_tests "${KYTY_TESTS_DIR}/shaderCfgTests.cpp")

add_executable(scalar_provenance_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ScalarProvenanceTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/gpu_format.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/hostMemory.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/NativeFloat16.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ReadLaneElimination.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMaterialization.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/SrtWalker.cpp"
)
target_link_libraries(scalar_provenance_tests fmt::fmt xbyak::xbyak)
target_include_directories(scalar_provenance_tests PRIVATE ${inc_headers})

add_executable(page_manager_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/PageManagerTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/pageManager.cpp"
)
target_link_libraries(page_manager_tests common)
target_include_directories(page_manager_tests PRIVATE ${inc_headers})

add_executable(perf_waits_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/PerfWaitsTests.cpp")
target_link_libraries(perf_waits_tests common)
target_include_directories(perf_waits_tests PRIVATE ${inc_headers})

add_executable(present_fx_config_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/PresentFxConfigTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/presentation/presentFxConfig.cpp"
)
target_include_directories(present_fx_config_tests PRIVATE ${inc_headers})

add_executable(frame_gen_pacer_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/FrameGenPacerTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/presentation/frameGenPacer.cpp"
)
target_include_directories(frame_gen_pacer_tests PRIVATE ${inc_headers})

add_executable(archive_file_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ArchiveFileTests.cpp"
)
target_link_libraries(archive_file_tests common ZArchive::zarchive)
target_include_directories(archive_file_tests PRIVATE ${inc_headers})

add_executable(exfat_image_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ExfatImageTests.cpp"
	"${KYTY_SOURCE_DIR}/common/exfatImage.cpp"
)
target_include_directories(exfat_image_tests PRIVATE ${KYTY_SOURCE_DIR})

add_executable(trophy_system_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/TrophySystemTests.cpp"
)
target_link_libraries(trophy_system_tests common)
target_include_directories(trophy_system_tests PRIVATE ${inc_headers})

add_executable(avplayer_file_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/AvPlayerFileTests.cpp"
	"${KYTY_SOURCE_DIR}/loader/timer.cpp"
	"${KYTY_SOURCE_DIR}/loader/guestHostFunction.cpp"
)
target_link_libraries(avplayer_file_tests common FFmpeg::ffmpeg ZArchive::zarchive)
if(KYTY_GUEST_CPU_FEX)
	target_link_libraries(avplayer_file_tests kyty_guest_cpu)
endif()
target_include_directories(avplayer_file_tests PRIVATE ${inc_headers})

add_executable(vdecsw_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/VdecswTests.cpp"
	"${KYTY_SOURCE_DIR}/libs/videoDec2Decoder.cpp"
	"${KYTY_SOURCE_DIR}/loader/timer.cpp"
)
target_link_libraries(vdecsw_tests common FFmpeg::ffmpeg)
target_include_directories(vdecsw_tests PRIVATE ${inc_headers})

add_executable(bit_array_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/BitArrayTests.cpp"
)
target_include_directories(bit_array_tests PRIVATE ${inc_headers})

add_executable(shader_check_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ShaderCheckTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/pipelineRecord.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/deviceQuirks.cpp"
)
target_include_directories(shader_check_tests PRIVATE ${inc_headers})
target_link_libraries(shader_check_tests Vulkan::Headers fmt::fmt nlohmann_json::nlohmann_json)

add_executable(address_layout_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/AddressLayoutTests.cpp"
)
target_include_directories(address_layout_tests PRIVATE ${inc_headers})

add_executable(lazy_reservation_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/LazyReservationTests.cpp"
)
target_include_directories(lazy_reservation_tests PRIVATE ${inc_headers})

add_executable(address_fold_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/AddressFoldTests.cpp"
)
target_include_directories(address_fold_tests PRIVATE ${inc_headers})

add_executable(lru_cache_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/LruCacheTests.cpp"
)
target_include_directories(lru_cache_tests PRIVATE ${inc_headers})

add_executable(shader_worker_pool_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ShaderWorkerPoolTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/shaderWorkerPool.cpp"
)
if(LINUX)
	target_link_libraries(shader_worker_pool_tests Threads::Threads)
endif()
target_include_directories(shader_worker_pool_tests PRIVATE ${inc_headers})

add_executable(guest_abi_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/GuestAbiTests.cpp"
)
target_include_directories(guest_abi_tests PRIVATE ${inc_headers})

add_executable(ime_dialog_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ImeDialogTests.cpp"
	"${KYTY_SOURCE_DIR}/libs/imeCommon.cpp"
	"${KYTY_SOURCE_DIR}/libs/imeDialog.cpp"
	"${KYTY_SOURCE_DIR}/loader/guestHostFunction.cpp"
)
if(KYTY_GUEST_CPU_FEX)
	target_link_libraries(ime_dialog_tests kyty_guest_cpu)
endif()
target_include_directories(ime_dialog_tests PRIVATE ${inc_headers})

add_executable(render_scale_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/RenderScaleTests.cpp")
target_link_libraries(render_scale_tests Vulkan::Headers)
target_include_directories(render_scale_tests PRIVATE ${inc_headers})

add_executable(surface_lifecycle_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/SurfaceLifecycleTests.cpp")
target_include_directories(surface_lifecycle_tests PRIVATE ${inc_headers})

add_executable(gpu_memory_budget_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/GpuMemoryBudgetTests.cpp")
target_include_directories(gpu_memory_budget_tests PRIVATE ${inc_headers})

add_executable(dispatch_split_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/DispatchSplitTests.cpp")

add_executable(texture_desc_memo_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/TextureDescMemoTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/textureDescMemo.cpp"
)
target_link_libraries(texture_desc_memo_tests Vulkan::Headers fmt::fmt common)
target_include_directories(texture_desc_memo_tests PRIVATE ${inc_headers})

add_executable(lane_branch_defaults_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/LaneBranchDefaultsTests.cpp")
target_include_directories(lane_branch_defaults_tests PRIVATE ${inc_headers})

add_executable(front_only_packets_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/FrontOnlyPacketsTests.cpp")
target_include_directories(front_only_packets_tests PRIVATE ${inc_headers})

add_executable(rp_ops_fold_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/RpOpsFoldTests.cpp")
target_include_directories(rp_ops_fold_tests PRIVATE ${inc_headers})

add_executable(dead_lane_defaults_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/DeadLaneDefaultsTests.cpp")
target_include_directories(dead_lane_defaults_tests PRIVATE ${inc_headers})

add_executable(stream_defaults_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/StreamDefaultsTests.cpp")
target_include_directories(stream_defaults_tests PRIVATE ${inc_headers})

add_executable(pipe_spin_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/PipeSpinTests.cpp")
target_include_directories(pipe_spin_tests PRIVATE ${inc_headers})

# Byte-pattern game patches (loader), the mods JSON schema, the Astro code-cave patches and the
# real-time game speed controller; also parses the shipped Astro presets.
add_executable(game_patch_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/GamePatchTests.cpp"
	"${KYTY_SOURCE_DIR}/loader/patternScan.cpp"
	"${KYTY_SOURCE_DIR}/loader/gamePatchPlan.cpp"
	"${KYTY_SOURCE_DIR}/loader/astroPatches.cpp"
	"${KYTY_SOURCE_DIR}/graphics/presentation/gameStep.cpp"
)
target_link_libraries(game_patch_tests nlohmann_json::nlohmann_json)
target_include_directories(game_patch_tests PRIVATE ${inc_headers})
target_compile_definitions(game_patch_tests PRIVATE
	KYTY_ASTRO_PRESETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/presets/PPSA21567"
	KYTY_PRESETS_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/presets")

# Guest memory poke / scan / chain / runtime patcher, against a fake address space.
add_executable(guest_poke_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/GuestPokeTests.cpp"
	"${KYTY_SOURCE_DIR}/loader/guestPoke.cpp"
	"${KYTY_SOURCE_DIR}/loader/guestRuntimePatcher.cpp"
	"${KYTY_SOURCE_DIR}/loader/guestPokeCommands.cpp"
	"${KYTY_SOURCE_DIR}/loader/patternScan.cpp"
	"${KYTY_SOURCE_DIR}/loader/gamePatchPlan.cpp"
)
target_link_libraries(guest_poke_tests nlohmann_json::nlohmann_json)
target_include_directories(guest_poke_tests PRIVATE ${inc_headers})

add_executable(fan_auto_policy_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/FanAutoPolicyTests.cpp")
target_include_directories(fan_auto_policy_tests PRIVATE ${inc_headers})
add_executable(half_rate_tiles_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/HalfRateTilesTests.cpp")
target_include_directories(half_rate_tiles_tests PRIVATE ${inc_headers})

add_executable(color_target_memo_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/ColorTargetMemoTests.cpp")
target_link_libraries(color_target_memo_tests Vulkan::Headers fmt::fmt common)
target_include_directories(color_target_memo_tests PRIVATE ${inc_headers})
target_include_directories(dispatch_split_tests PRIVATE ${inc_headers})

add_executable(record_shadow_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/RecordShadowTests.cpp")
target_include_directories(record_shadow_tests PRIVATE ${inc_headers})

add_executable(pipeline_probe_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/PipelineProbeTests.cpp")
target_include_directories(pipeline_probe_tests PRIVATE ${inc_headers})

add_executable(register_override_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/RegisterOverrideTests.cpp")
target_include_directories(register_override_tests PRIVATE ${inc_headers})

add_executable(gpu_diagnostics_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/GpuDiagnosticsTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/pipelineStats.cpp"
)
target_link_libraries(gpu_diagnostics_tests Vulkan::Headers fmt::fmt common)
target_include_directories(gpu_diagnostics_tests PRIVATE ${inc_headers})

add_executable(memory_tracker_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/MemoryTrackerTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/pageManager.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/memoryTracker.cpp"
)
target_link_libraries(memory_tracker_tests fmt::fmt common)
target_include_directories(memory_tracker_tests PRIVATE ${inc_headers})

add_executable(shader_vertex_metadata_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ShaderVertexMetadataTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/hostMemory.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/shaderVertexMetadata.cpp"
)
target_include_directories(shader_vertex_metadata_tests PRIVATE ${inc_headers})

add_executable(resource_materialization_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ResourceMaterializationTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/gpu_format.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/hostMemory.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMaterialization.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMemo.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMemoRebase.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/SrtWalker.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/walkReader.cpp"
)
target_link_libraries(resource_materialization_tests fmt::fmt xbyak::xbyak)
target_include_directories(resource_materialization_tests PRIVATE ${inc_headers})

add_executable(walk_fan_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/WalkFanTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/gpu_format.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/hostMemory.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/walkFan.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/walkReader.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMaterialization.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMemo.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMemoRebase.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/SrtWalker.cpp"
)
target_link_libraries(walk_fan_tests fmt::fmt xbyak::xbyak)
target_include_directories(walk_fan_tests PRIVATE ${inc_headers})

add_executable(resource_tracking_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ResourceTrackingTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/guest_gpu/gpu_format.cpp"
	"${KYTY_SOURCE_DIR}/graphics/host_gpu/hostMemory.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/shaderPixelParameter.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/SrtWalker.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceTracking.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ResourceMaterialization.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ShaderInfoCollection.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/ManualInterpolation.cpp"
)
target_link_libraries(resource_tracking_tests fmt::fmt xbyak::xbyak)
target_include_directories(resource_tracking_tests PRIVATE ${inc_headers})

add_executable(audio_out2_port_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/AudioOut2PortTests.cpp"
	"${KYTY_SOURCE_DIR}/libs/libAudio2.cpp"
	"${KYTY_SOURCE_DIR}/loader/timer.cpp"
)
target_link_libraries(audio_out2_port_tests common fmt::fmt)
target_include_directories(audio_out2_port_tests PRIVATE ${inc_headers})

add_executable(audio_out_timing_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/AudioOutTimingTests.cpp")
target_link_libraries(audio_out_timing_tests common fmt::fmt SDL3::SDL3-static)
target_include_directories(audio_out_timing_tests PRIVATE ${inc_headers})

add_executable(ngs2_sampler_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/Ngs2SamplerTests.cpp"
	"${KYTY_SOURCE_DIR}/loader/timer.cpp"
	"${KYTY_SOURCE_DIR}/loader/guestHostFunction.cpp"
)
target_link_libraries(ngs2_sampler_tests common fmt::fmt LibAtrac9)
if(KYTY_GUEST_CPU_FEX)
	target_link_libraries(ngs2_sampler_tests kyty_guest_cpu)
endif()
target_include_directories(ngs2_sampler_tests PRIVATE ${inc_headers})

add_executable(pad_haptics_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/PadHapticsTests.cpp"
)
target_link_libraries(pad_haptics_tests common fmt::fmt SDL3::SDL3-static opus)
target_include_directories(pad_haptics_tests PRIVATE ${inc_headers})

add_executable(controller_settings_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ControllerSettingsTests.cpp"
)
target_link_libraries(controller_settings_tests common fmt::fmt SDL3::SDL3-static)
target_include_directories(controller_settings_tests PRIVATE ${inc_headers})

add_executable(ftz32_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/Ftz32Tests.cpp")
target_include_directories(ftz32_tests PRIVATE ${inc_headers})
add_executable(bda_table_size_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/BdaTableSizeTests.cpp")
target_include_directories(bda_table_size_tests PRIVATE ${inc_headers})
add_executable(ds_swizzle_lanes_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/DsSwizzleLanesTests.cpp")
target_include_directories(ds_swizzle_lanes_tests PRIVATE ${inc_headers})
add_executable(knob_defaults_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/KnobDefaultsTests.cpp")
target_include_directories(knob_defaults_tests PRIVATE ${inc_headers})
add_executable(lane_election_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/LaneElectionTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/frontend/translate/LaneElection.cpp"
)
target_link_libraries(lane_election_tests fmt::fmt xbyak::xbyak)
target_include_directories(lane_election_tests PRIVATE ${inc_headers})
add_executable(loop_guard_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/LoopGuardTests.cpp"
	"${KYTY_SOURCE_DIR}/graphics/shader/recompiler/ir/passes/LoopGuardPlan.cpp"
)
target_link_libraries(loop_guard_tests fmt::fmt xbyak::xbyak)
target_include_directories(loop_guard_tests PRIVATE ${inc_headers})

add_executable(guarded_select_fold_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/GuardedSelectFoldTests.cpp")
target_link_libraries(guarded_select_fold_tests fmt::fmt xbyak::xbyak)
target_include_directories(guarded_select_fold_tests PRIVATE ${inc_headers})

add_executable(pad_script_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/PadScriptTests.cpp")
target_link_libraries(pad_script_tests common fmt::fmt)
target_include_directories(pad_script_tests PRIVATE ${inc_headers})

add_executable(host_input_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/HostInputTests.cpp")
target_link_libraries(host_input_tests common fmt::fmt SDL3::SDL3-static)
target_include_directories(host_input_tests PRIVATE ${inc_headers})

add_executable(save_data_memory_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/SaveDataMemoryTests.cpp"
)
target_link_libraries(save_data_memory_tests common fmt::fmt)
target_include_directories(save_data_memory_tests PRIVATE ${inc_headers})

add_executable(png_enc_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/PngEncTests.cpp")
target_link_libraries(png_enc_tests common fmt::fmt)
target_include_directories(png_enc_tests PRIVATE ${inc_headers})

add_executable(ces_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/CesTests.cpp")
target_link_libraries(ces_tests common fmt::fmt SDL3::SDL3-static)
target_include_directories(ces_tests PRIVATE ${inc_headers})

add_executable(rtc_format_tests EXCLUDE_FROM_ALL "${KYTY_TESTS_DIR}/RtcFormatTests.cpp")
target_link_libraries(rtc_format_tests common fmt::fmt)
target_include_directories(rtc_format_tests PRIVATE ${inc_headers})

add_executable(save_data_dialog_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/SaveDataDialogTests.cpp"
	"${KYTY_SOURCE_DIR}/libs/dialog.cpp"
)
target_link_libraries(save_data_dialog_tests common fmt::fmt)
target_include_directories(save_data_dialog_tests PRIVATE ${inc_headers})

add_kyty_full_emulator_test(http_uri_parse_tests
	"${KYTY_TESTS_DIR}/HttpUriParseTests.cpp")

add_executable(event_queue_lifetime_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/EventQueueLifetimeTests.cpp"
	"${KYTY_SOURCE_DIR}/kernel/eventQueue.cpp"
	"${KYTY_SOURCE_DIR}/loader/timer.cpp"
)
target_link_libraries(event_queue_lifetime_tests common fmt::fmt)
target_include_directories(event_queue_lifetime_tests PRIVATE ${inc_headers})

add_kyty_full_emulator_test(kernel_file_system_tests
	"${KYTY_TESTS_DIR}/KernelFileSystemTests.cpp")
target_link_libraries(kernel_file_system_tests ZArchive::zarchive)

add_executable(case_insensitive_path_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/CaseInsensitivePathTests.cpp"
	"${KYTY_SOURCE_DIR}/kernel/caseInsensitivePath.cpp"
)
target_include_directories(case_insensitive_path_tests PRIVATE ${inc_headers})

add_executable(sync_on_address_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/SyncOnAddressTests.cpp"
	"${KYTY_SOURCE_DIR}/kernel/syncOnAddress.cpp"
)
target_link_libraries(sync_on_address_tests common)
target_include_directories(sync_on_address_tests PRIVATE ${inc_headers})

add_executable(image_page_table_tests EXCLUDE_FROM_ALL
	"${KYTY_TESTS_DIR}/ImagePageTableTests.cpp"
)
target_link_libraries(image_page_table_tests common fmt::fmt)
target_include_directories(image_page_table_tests PRIVATE ${inc_headers})

add_kyty_full_emulator_test(shader_recompiler_compute_tests "${KYTY_TESTS_DIR}/ShaderRecompilerComputeTests.cpp")

set(gpu_test_generated_dir "${PROJECT_BINARY_DIR}/gpu_test_shaders")
set(gpu_test_ms_depth_source
	"${gpu_tiler_shader_dir}/gpu_test_ms_depth.comp")
set(gpu_test_ms_depth_spv
	"${gpu_test_generated_dir}/gpu_test_ms_depth.spv")
set(gpu_test_ms_depth_header
	"${gpu_test_generated_dir}/gpu_test_ms_depth_spv.h")
add_custom_command(
	OUTPUT "${gpu_test_ms_depth_header}"
	COMMAND ${CMAKE_COMMAND} -E make_directory "${gpu_test_generated_dir}"
	COMMAND "${KYTY_GLSLANG_VALIDATOR}" -V --target-env vulkan1.3 -Os
	        -o "${gpu_test_ms_depth_spv}" "${gpu_test_ms_depth_source}"
	COMMAND ${CMAKE_COMMAND} -DINPUT=${gpu_test_ms_depth_spv}
	        -DOUTPUT=${gpu_test_ms_depth_header} -DSYMBOL=GPU_TEST_MS_DEPTH_SPV
	        -P "${KYTY_SOURCE_DIR}/embed_spirv.cmake"
	DEPENDS "${gpu_test_ms_depth_source}"
	VERBATIM
)
target_sources(shader_recompiler_compute_tests PRIVATE
	"${gpu_test_ms_depth_header}")

add_kyty_full_emulator_test(virtual_memory_allocation_tests "${KYTY_TESTS_DIR}/VirtualMemoryAllocationTests.cpp")
# GpuPipeline::RecordThread handoff; run with KYTY_PIPE_BATCH=0 and =1.
add_kyty_full_emulator_test(gpu_pipeline_batch_tests "${KYTY_TESTS_DIR}/GpuPipelineBatchTests.cpp")
target_compile_definitions(virtual_memory_allocation_tests PRIVATE
	KYTY_VIRTUAL_MEMORY_ALLOCATION_TESTS=1)

# These tests use exceptions.
if(NOT KYTY_CLANG_CL)
	foreach(kyty_exception_test scalar_provenance_tests resource_tracking_tests
			virtual_memory_allocation_tests)
		target_compile_options(${kyty_exception_test} PRIVATE -fexceptions)
	endforeach()
endif()

if(BUILD_TESTING)
	add_test(NAME emulator_user_name_cli
	         COMMAND $<TARGET_FILE:kyty_emulator> --help --user-name 1234567890123456)
	add_test(NAME emulator_user_name_too_long
	         COMMAND $<TARGET_FILE:kyty_emulator> --help --user-name 12345678901234567)
	set_tests_properties(emulator_user_name_too_long PROPERTIES WILL_FAIL TRUE)
	add_test(NAME emulator_present_mode_cli
	         COMMAND $<TARGET_FILE:kyty_emulator> --help --present-mode Immediate)
	add_test(NAME emulator_present_mode_invalid
	         COMMAND $<TARGET_FILE:kyty_emulator> --help --present-mode Invalid)
	set_tests_properties(emulator_present_mode_invalid PROPERTIES WILL_FAIL TRUE)
	add_test(NAME ime_dialog COMMAND $<TARGET_FILE:ime_dialog_tests>)
	add_test(NAME shader_cfg COMMAND $<TARGET_FILE:shader_cfg_tests>)
	add_test(NAME scalar_provenance COMMAND $<TARGET_FILE:scalar_provenance_tests>)
	add_test(NAME guarded_select_fold COMMAND $<TARGET_FILE:guarded_select_fold_tests>)
	add_test(NAME image_page_table COMMAND $<TARGET_FILE:image_page_table_tests>)
	add_test(NAME memory_tracker COMMAND $<TARGET_FILE:memory_tracker_tests>)
	add_test(NAME render_scale COMMAND $<TARGET_FILE:render_scale_tests>)
	add_test(NAME gpu_diagnostics COMMAND $<TARGET_FILE:gpu_diagnostics_tests>)
	add_test(NAME gpu_memory_budget COMMAND $<TARGET_FILE:gpu_memory_budget_tests>)
	add_test(NAME surface_lifecycle COMMAND $<TARGET_FILE:surface_lifecycle_tests>)
	add_test(NAME page_manager COMMAND $<TARGET_FILE:page_manager_tests>)
	add_test(NAME perf_waits COMMAND $<TARGET_FILE:perf_waits_tests>)
	add_test(NAME present_fx_config COMMAND $<TARGET_FILE:present_fx_config_tests>)
	add_test(NAME frame_gen_pacer COMMAND $<TARGET_FILE:frame_gen_pacer_tests>)
	add_test(NAME archive_file COMMAND $<TARGET_FILE:archive_file_tests>)
	add_test(NAME exfat_image COMMAND $<TARGET_FILE:exfat_image_tests>)
	add_test(NAME trophy_system COMMAND $<TARGET_FILE:trophy_system_tests>)
	add_test(NAME avplayer_file COMMAND $<TARGET_FILE:avplayer_file_tests>)
	add_test(NAME vdecsw COMMAND $<TARGET_FILE:vdecsw_tests>)
	add_test(NAME bit_array COMMAND $<TARGET_FILE:bit_array_tests>)
	add_test(NAME shader_check COMMAND $<TARGET_FILE:shader_check_tests>)
	add_test(NAME address_layout COMMAND $<TARGET_FILE:address_layout_tests>)
	add_test(NAME lazy_reservation COMMAND $<TARGET_FILE:lazy_reservation_tests>)
	add_test(NAME address_fold COMMAND $<TARGET_FILE:address_fold_tests>)
	add_test(NAME lru_cache COMMAND $<TARGET_FILE:lru_cache_tests>)
	add_test(NAME shader_worker_pool COMMAND $<TARGET_FILE:shader_worker_pool_tests>)
	add_test(NAME guest_abi COMMAND $<TARGET_FILE:guest_abi_tests>)
	add_test(NAME shader_vertex_metadata COMMAND $<TARGET_FILE:shader_vertex_metadata_tests>)
	add_test(NAME resource_materialization COMMAND $<TARGET_FILE:resource_materialization_tests>)
	add_test(NAME resource_tracking COMMAND $<TARGET_FILE:resource_tracking_tests>)
	add_test(NAME event_queue_lifetime COMMAND $<TARGET_FILE:event_queue_lifetime_tests>)
	add_test(NAME kernel_file_system COMMAND $<TARGET_FILE:kernel_file_system_tests>)
	add_test(NAME case_insensitive_path COMMAND $<TARGET_FILE:case_insensitive_path_tests>)
	add_test(NAME sync_on_address COMMAND $<TARGET_FILE:sync_on_address_tests>)
	add_test(NAME audio_out2_port COMMAND $<TARGET_FILE:audio_out2_port_tests>)
	add_test(NAME audio_out_timing COMMAND $<TARGET_FILE:audio_out_timing_tests>)
	add_test(NAME ngs2_sampler COMMAND $<TARGET_FILE:ngs2_sampler_tests>)
	add_test(NAME pad_haptics COMMAND $<TARGET_FILE:pad_haptics_tests>)
	add_test(NAME controller_settings COMMAND $<TARGET_FILE:controller_settings_tests>)
	add_test(NAME pad_script COMMAND $<TARGET_FILE:pad_script_tests>)
	add_test(NAME pipeline_probe COMMAND $<TARGET_FILE:pipeline_probe_tests>)
	add_test(NAME register_override COMMAND $<TARGET_FILE:register_override_tests>)
	add_test(NAME walk_fan COMMAND $<TARGET_FILE:walk_fan_tests>)
	add_test(NAME ftz32 COMMAND $<TARGET_FILE:ftz32_tests>)
	add_test(NAME bda_table_size COMMAND $<TARGET_FILE:bda_table_size_tests>)
	add_test(NAME loop_guard COMMAND $<TARGET_FILE:loop_guard_tests>)
	add_test(NAME lane_election COMMAND $<TARGET_FILE:lane_election_tests>)
	add_test(NAME host_input COMMAND $<TARGET_FILE:host_input_tests>)
	add_test(NAME save_data_memory COMMAND $<TARGET_FILE:save_data_memory_tests>)
	add_test(NAME png_enc COMMAND $<TARGET_FILE:png_enc_tests>)
	add_test(NAME ces COMMAND $<TARGET_FILE:ces_tests>)
	add_test(NAME rtc_format COMMAND $<TARGET_FILE:rtc_format_tests>)
	add_test(NAME save_data_dialog COMMAND $<TARGET_FILE:save_data_dialog_tests>)
	add_test(NAME http_uri_parse COMMAND $<TARGET_FILE:http_uri_parse_tests>)
	add_test(NAME game_patch COMMAND $<TARGET_FILE:game_patch_tests>)
	add_test(NAME shader_recompiler_compute COMMAND $<TARGET_FILE:shader_recompiler_compute_tests>)
	add_test(NAME shader_recompiler_alignbyte
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --alignbyte-only)
	add_test(NAME graphics_pipeline_rasterization
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --polygon-mode-only)
	add_test(NAME graphics_draw_offsets
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --draw-offset-only)
	add_test(NAME virtual_memory_allocation
		COMMAND $<TARGET_FILE:virtual_memory_allocation_tests>)
	add_test(NAME guest_red_zone_patcher
		COMMAND $<TARGET_FILE:virtual_memory_allocation_tests> --red-zone-patcher-only)
	add_test(NAME command_scheduler_timeline
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --scheduler-only)
	add_test(NAME stream_buffer_ring
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --stream-buffer-only)
	add_test(NAME gpu_command_lane
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --gpu-command-lane-only)
	add_test(NAME pm4_context_state
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --context-state-only)
	add_test(NAME gpu_tiler
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --gpu-tiler-only)
	add_test(NAME image_transfer_layout
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --image-layout-only)

	add_test(NAME texture_cache_layered_image
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --layered-image-only)
	add_test(NAME host_image_allocation
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --host-image-allocation-only)
	add_test(NAME texture_cache_image_views
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --image-view-cache-only)
	add_test(NAME texture_cache_storage_sampled
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --storage-sampled-only)
	add_test(NAME texture_cache_depth_readback
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --depth-readback-only)
	add_test(NAME compute_meta_clear_classification
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --compute-meta-clear-only)
	add_test(NAME buffer_cache_dirty_gc
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --buffer-cache-gc-only)
	add_test(NAME color_render_target_1d
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --rt1d-only)

	add_test(NAME texture_cache_image_overlap
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --image-overlap-only)
	add_test(NAME texture_cache_htile_clear
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --htile-clear-only)
	add_test(NAME buffer_cache_ranges
		COMMAND $<TARGET_FILE:shader_recompiler_compute_tests> --buffer-cache-range-only)

	add_custom_target(kyty_tests DEPENDS
		ime_dialog_tests
		shader_cfg_tests
		scalar_provenance_tests
		guarded_select_fold_tests
		image_page_table_tests
		memory_tracker_tests
		page_manager_tests
		archive_file_tests
		exfat_image_tests
		trophy_system_tests
		avplayer_file_tests
		vdecsw_tests
		bit_array_tests
		shader_check_tests
		lru_cache_tests
		shader_worker_pool_tests
		guest_abi_tests
		shader_vertex_metadata_tests
		resource_materialization_tests
		resource_tracking_tests
		event_queue_lifetime_tests
		kernel_file_system_tests
		case_insensitive_path_tests
		sync_on_address_tests
		shader_recompiler_compute_tests
		virtual_memory_allocation_tests
		address_layout_tests
		lazy_reservation_tests
		address_fold_tests
		audio_out2_port_tests
		audio_out_timing_tests
		ngs2_sampler_tests
		pad_haptics_tests
		controller_settings_tests
		pad_script_tests
		ftz32_tests
		bda_table_size_tests
		loop_guard_tests
		lane_election_tests
		host_input_tests
		save_data_memory_tests
		png_enc_tests
		ces_tests
		rtc_format_tests
		save_data_dialog_tests
		http_uri_parse_tests
		game_patch_tests
	)
endif()

# Test Darwin signal-context restoration for SSE4a instructions.
if(APPLE AND (CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64" OR
		(NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")))
	add_executable(macos_sse4a_tests EXCLUDE_FROM_ALL
		"${KYTY_TESTS_DIR}/macosSse4aTests.cpp"
		"${KYTY_SOURCE_DIR}/loader/x64InstructionEmulator.cpp"
		"${KYTY_SOURCE_DIR}/loader/guestInstructionPatcher.cpp"
	)
	target_link_libraries(macos_sse4a_tests common fmt::fmt Zydis::Zydis xbyak::xbyak)
	target_include_directories(macos_sse4a_tests PRIVATE ${inc_headers})
	if(BUILD_TESTING)
		add_test(NAME macos_sse4a COMMAND $<TARGET_FILE:macos_sse4a_tests>)
		set_tests_properties(macos_sse4a PROPERTIES TIMEOUT 15)
		add_dependencies(kyty_tests macos_sse4a_tests)
	endif()
endif()

if(KYTY_GUEST_CPU_FEX)
	# Full emulator sources: the import-path test resolves real libC records from the symbol database.
	add_kyty_full_emulator_test(guest_cpu_fex_tests "${KYTY_TESTS_DIR}/GuestCpuFexTests.cpp")
	if(BUILD_TESTING)
		add_test(NAME guest_cpu_fex COMMAND $<TARGET_FILE:guest_cpu_fex_tests>)
		set_tests_properties(guest_cpu_fex PROPERTIES TIMEOUT 300)
		add_dependencies(kyty_tests guest_cpu_fex_tests)
	endif()
endif()

# Offline driver check of --dump-shaders output (scripts/android/check-shaders.sh).
if(UNIX)
	add_executable(shader_checker EXCLUDE_FROM_ALL
		"${KYTY_SOURCE_DIR}/tools/shader_checker/main.cpp"
		"${KYTY_SOURCE_DIR}/tools/shader_checker/checkerDevice.cpp"
		"${KYTY_SOURCE_DIR}/tools/shader_checker/checkerPipeline.cpp"
		"${KYTY_SOURCE_DIR}/graphics/host_gpu/renderer/pipeline/pipelineRecord.cpp"
		"${KYTY_SOURCE_DIR}/graphics/shader/deviceQuirks.cpp")
	target_include_directories(shader_checker PRIVATE ${inc_headers})
	target_link_libraries(shader_checker Vulkan::Headers spirv-tools fmt::fmt
		nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})
endif()

if(KYTY_ANDROID)
	# SDLActivity dlopen()s libmain.so and calls its exported SDL_main().
	add_library(kyty_emulator SHARED "${KYTY_SOURCE_DIR}/main.cpp" ${kyty_emulator_src})
	set_target_properties(kyty_emulator PROPERTIES OUTPUT_NAME main)
	add_dependencies(kyty_emulator ${KYTY_ADRENOTOOLS_HOOKS})
else()
	add_executable(kyty_emulator "${KYTY_SOURCE_DIR}/main.cpp" ${kyty_emulator_src})
endif()
configure_macos_guest_address_space(kyty_emulator)

set(KYTY_TROPHY_UNLOCK_SOUND "${CMAKE_CURRENT_SOURCE_DIR}/assets/sounds/trophy-unlock.wav")
add_custom_target(kyty_trophy_sound
	COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:kyty_emulator>/assets/sounds"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "${KYTY_TROPHY_UNLOCK_SOUND}"
		"$<TARGET_FILE_DIR:kyty_emulator>/assets/sounds/trophy-unlock.wav"
	VERBATIM)
add_dependencies(kyty_emulator kyty_trophy_sound)
install(FILES "${KYTY_TROPHY_UNLOCK_SOUND}" DESTINATION assets/sounds)

add_custom_target(kyty_touch_cursors
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		"${CMAKE_CURRENT_SOURCE_DIR}/assets/cursors"
		"$<TARGET_FILE_DIR:kyty_emulator>/assets/cursors"
	VERBATIM)
add_dependencies(kyty_emulator kyty_touch_cursors)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/cursors" DESTINATION assets)

target_link_libraries(kyty_emulator ${kyty_emulator_link_libraries})
if (WIN32)
	target_link_libraries(kyty_emulator opengl32)
	target_link_libraries(kyty_emulator iphlpapi)
	target_link_libraries(kyty_emulator setupapi)
	target_link_libraries(kyty_emulator ws2_32)
endif()
if (KYTY_CLANG_CL)
	target_link_libraries(kyty_emulator onecore)
endif()
# Bionic has no libpthread.a; pthread lives in libc.
if (CLANG AND NOT KYTY_CLANG_CL AND NOT KYTY_ANDROID)
	target_link_libraries(kyty_emulator pthread)
endif()
# dlopen/dlsym/dladdr for RenderDoc.
target_link_libraries(kyty_emulator ${CMAKE_DL_LIBS})
target_include_directories(kyty_emulator PRIVATE ${inc_headers})

clang_tidy_check(kyty_emulator "" "${check_headers}" "${inc_headers}")

include_what_you_use(kyty_emulator "${inc_headers}")

set(KYTY_EMULATOR_MAP_NAME "kyty_emulator_${KYTY_COMPILER_ID}_${KYTY_LINKER_ID}.map")

set(KYTY_EMULATOR_MAP_LINK_PATH "${CMAKE_CURRENT_BINARY_DIR}/${KYTY_EMULATOR_MAP_NAME}")
set(KYTY_EMULATOR_PDB_LINK_PATH "${CMAKE_CURRENT_BINARY_DIR}/kyty_emulator.pdb")

if(KYTY_CLANG_CL)
	target_link_options(kyty_emulator PRIVATE
		"/DYNAMICBASE:NO"
		"/DEBUG:FULL"
		"/PDB:${KYTY_EMULATOR_PDB_LINK_PATH}"
		"/lldmap:${KYTY_EMULATOR_MAP_LINK_PATH}"
	)
	add_custom_command(TARGET kyty_emulator POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${KYTY_THIRD_PARTY_DIR}/winpthread/bin/libwinpthread-1.dll" $<TARGET_FILE_DIR:kyty_emulator>/libwinpthread-1.dll)
elseif(WIN32 OR LINUX)
	set_target_properties(kyty_emulator PROPERTIES LINK_FLAGS "${KYTY_LD_OPTIONS}")
	# LINK_FLAGS is a space-delimited string: a -Map path containing spaces would
	# be split into bogus arguments, so pass it as a discrete link option instead.
	target_link_options(kyty_emulator PRIVATE "-Wl,-Map=${KYTY_EMULATOR_MAP_LINK_PATH}")
endif()

# Android keeps the symbols in the build tree for profiling and crash symbolization; the APK
# packaging step strips the copy it installs.
if(LINUX AND NOT ANDROID)
    target_link_options(kyty_emulator PRIVATE
        $<$<CONFIG:Release>:-Wl,--strip-all>
    )
endif()

if(APPLE)
	# The emulator writes x86-64 trampolines/PLT stubs into memory and executes them, and
	# runs guest code under Rosetta. That requires the JIT / unsigned-executable-memory
	# entitlements, so re-sign the binary after every link (an unsigned/relinked binary
	# reverts to the hardened defaults and aborts when it first executes written code).
	add_custom_command(TARGET kyty_emulator POST_BUILD
		COMMAND codesign -s - --force --options runtime
			--entitlements "${KYTY_SOURCE_DIR}/macos_jit.entitlements"
			$<TARGET_FILE:kyty_emulator>
		COMMENT "Codesign kyty_emulator with JIT entitlements (macOS)")
endif()

install(TARGETS kyty_emulator DESTINATION .)
if(KYTY_BUILD_LAUNCHER)
	add_subdirectory("${KYTY_SOURCE_DIR}/launcher" "${CMAKE_CURRENT_BINARY_DIR}/launcher")

	if(LINUX)
		target_link_options(launcher PRIVATE $<$<CONFIG:Release>:-Wl,--strip-all>)
	endif()
endif()
if(KYTY_CLANG_CL)
	install(FILES "${KYTY_THIRD_PARTY_DIR}/winpthread/bin/libwinpthread-1.dll" DESTINATION .)
endif()
