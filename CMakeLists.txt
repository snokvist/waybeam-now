cmake_minimum_required(VERSION 3.20)
project(waybeam_now C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# devourer is the radio library: the vendored copy (third_party/README.md) or a
# checkout via -DNOW_DEVOURER_DIR=<path>. Chip set = the target adapters
# (D10): RTL8733BU (8733B, as the camera only), RTL8812BU (Jaguar2 8822B), RTL8812CU (Jaguar3
# 8822C), RTL8812EU (Jaguar3 8822E), RTL8812AU (Jaguar1); MT7612U as the
# ground only. Everything else off.
# NOW_CAMERA (the camera builds, docs/DISTRIBUTION.md §2) drops the 8812BU and
# the MT7612U, and links with LTO, --gc-sections and no PIE: a smaller binary,
# the same code paths.
option(NOW_CAMERA "Camera build: no RTL8812BU or MT7612U backend; LTO, gc-sections, no PIE" OFF)
if(NOW_CAMERA)
  set(_now_not_camera OFF)
else()
  set(_now_not_camera ON)
endif()
set(DEVOURER_JAGUAR1        ON  CACHE BOOL "" FORCE)  # RTL8812AU
set(DEVOURER_8814           OFF CACHE BOOL "" FORCE)
set(DEVOURER_JAGUAR2_8822B  ${_now_not_camera} CACHE BOOL "" FORCE)  # RTL8812BU, not on the camera build
set(DEVOURER_JAGUAR2_8821C  OFF CACHE BOOL "" FORCE)
set(DEVOURER_JAGUAR3_8822C  ON  CACHE BOOL "" FORCE)
set(DEVOURER_JAGUAR3_8822E  ON  CACHE BOOL "" FORCE)
set(DEVOURER_8733B          ON  CACHE BOOL "" FORCE)
set(DEVOURER_KESTREL_8852B  OFF CACHE BOOL "" FORCE)
set(DEVOURER_KESTREL_8852C  OFF CACHE BOOL "" FORCE)
set(DEVOURER_MT7612U        ${_now_not_camera} CACHE BOOL "" FORCE)  # ground only (radio.cpp refuses it as the camera)
# A PCIe card as the adapter (--adapter pci:BDF; the ground only): an RTL8822CE, or
# an MT7921 / MT7922. On for a Linux PC; off for a camera, a cross build and Android.
# A build folder from before 2026-12-30 keeps its OFF: -DNOW_PCIE=ON there.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND NOT NOW_CAMERA)
  set(_now_pc ON)
else()
  set(_now_pc OFF)
endif()
option(NOW_PCIE "PCIe adapters (Linux)" ${_now_pc})
set(DEVOURER_PCIE ${NOW_PCIE} CACHE BOOL "" FORCE)
set(DEVOURER_MT7921 ${NOW_PCIE} CACHE BOOL "" FORCE)
set(NOW_DEVOURER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/devourer" CACHE PATH "devourer source tree")
if(NOW_CAMERA)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT _now_ipo OUTPUT _now_ipo_err LANGUAGES C CXX)
  if(NOT _now_ipo)
    message(FATAL_ERROR "NOW_CAMERA needs LTO, which this toolchain lacks: ${_now_ipo_err}")
  endif()
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
  # Unused sections out, and a fixed load address (no PIE, so no ASLR): on
  # the CV610 build, -168 KB and -61 KB. Set here so devourer gets them too.
  add_compile_options(-ffunction-sections -fdata-sections -fno-pie)
  add_link_options(-Wl,--gc-sections -no-pie)
endif()
add_subdirectory(${NOW_DEVOURER_DIR} ${CMAKE_BINARY_DIR}/devourer EXCLUDE_FROM_ALL)
# D38 (the ground in an Android app): the Jaguar1 and 8733B sources use
# std::jthread, which the NDK's libc++ (r27) keeps behind -fexperimental-library.
if(ANDROID)
  target_compile_options(devourer PRIVATE -fexperimental-library)
  target_link_libraries(devourer PRIVATE c++experimental)  # static: still reaches the final link
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(libusb REQUIRED IMPORTED_TARGET libusb-1.0)
find_package(Threads REQUIRED)

add_compile_options(-Wall -Wextra -Wno-unused-parameter)

# Pure core: header-only, no devourer, no I/O (include/now/{wire,receiver,sender,queue,link}.h).
add_library(now_core INTERFACE)
target_include_directories(now_core INTERFACE include)

# Device-facing layer: the devourer glue.
add_library(now_io STATIC src/radio.cpp src/sockets.cpp)
target_include_directories(now_io PUBLIC include PRIVATE ${NOW_DEVOURER_DIR}/examples/common)
target_link_libraries(now_io PUBLIC now_core devourer PkgConfig::libusb Threads::Threads)
if(NOW_PCIE)
  target_compile_definitions(now_io PRIVATE NOW_PCIE)
endif()

# Bench tool for cells 1 and 2 (docs/BENCH.md).
add_executable(now_bench src/now_bench.cpp)
target_link_libraries(now_bench PRIVATE now_io)

# The link (ARCHITECTURE §4-§7).
# The ground's venc FEC filter (protocols/venc-fec.md): pure, outside now_core.
add_library(now_fec STATIC src/fec.cpp src/rlc.cpp)
target_include_directories(now_fec PUBLIC include)

# RTP H.265 to access units, for ground apps: pure, not used by now_link.
add_library(now_h265 STATIC src/h265_depay.cpp)
target_include_directories(now_h265 PUBLIC include)

# D38: the link as a call (include/now/now_link.h), and the program around it.
add_library(now_link_lib STATIC src/now_link.cpp src/health_http.cpp src/tunnel.cpp src/state.cpp)
target_link_libraries(now_link_lib PUBLIC now_io now_fec)
add_executable(now_link src/now_link_main.cpp)
target_link_libraries(now_link PRIVATE now_link_lib)

# The camera's CRSF RC relay (src/rc/) and MSP OSD (src/osd/): C, no
# devourer, no SDK. src/common/ is what both share.
add_library(wbn_sys STATIC src/common/wbn_sys.c)
target_include_directories(wbn_sys PUBLIC src/common)
add_library(wbn_crsf STATIC src/rc/crsf_fwd.c src/rc/rc_osd.c)
target_link_libraries(wbn_crsf PUBLIC wbn_osd_core)  # msp_frame
target_include_directories(wbn_crsf PUBLIC src/rc include)  # include: now/report.h
add_executable(wbn_rc src/rc/wbn_rc.c)
target_link_libraries(wbn_rc PRIVATE wbn_crsf wbn_sys)
# The camera's venc adaptor (D40): the capacity statement in, venc's API out.
add_executable(wbn_venc src/venc/wbn_venc.c)
target_include_directories(wbn_venc PRIVATE include)  # now/statement.h
target_link_libraries(wbn_venc PRIVATE wbn_sys)
# The camera's settings helper (D51): SETs from the ground, applied by the settings CGI.
add_executable(wbn_set src/set/wbn_set.c)
target_include_directories(wbn_set PRIVATE include)  # now/settings.h
target_link_libraries(wbn_set PRIVATE wbn_sys)
add_library(wbn_osd_core STATIC src/osd/msp_dp.c src/osd/osd_render.c)
target_include_directories(wbn_osd_core PUBLIC src/osd)
# The font sheet's PNG decoder, decode-only (third_party/README.md).
add_library(lodepng STATIC third_party/lodepng/lodepng.c)
target_include_directories(lodepng PUBLIC third_party/lodepng)
target_compile_definitions(lodepng PUBLIC LODEPNG_NO_COMPILE_ENCODER LODEPNG_NO_COMPILE_CPP)
target_compile_options(lodepng PRIVATE -w)
# The overlay wbn_osd draws on: file (the host: a PPM picture), mirgn
# (Star6E MI_RGN) or hirgn (CV610 ss_mpi region). The camera builds set it.
set(WBN_OSD_BACKEND file CACHE STRING "wbn_osd overlay: file, mirgn or hirgn")
set_property(CACHE WBN_OSD_BACKEND PROPERTY STRINGS file mirgn hirgn)
if(NOT WBN_OSD_BACKEND MATCHES "^(file|mirgn|hirgn)$")
  message(FATAL_ERROR "WBN_OSD_BACKEND=${WBN_OSD_BACKEND}: use file, mirgn or hirgn")
endif()
add_executable(wbn_osd src/osd/wbn_osd.c src/osd/osd_backend_${WBN_OSD_BACKEND}.c)
target_link_libraries(wbn_osd PRIVATE wbn_osd_core wbn_sys lodepng ${CMAKE_DL_LIBS})
# The SoC backends load their SDK at run time, so the host compiles them too
# (compile only: the camera builds link one through WBN_OSD_BACKEND).
add_library(wbn_osd_backends OBJECT src/osd/osd_backend_mirgn.c src/osd/osd_backend_hirgn.c)
target_include_directories(wbn_osd_backends PRIVATE src/osd)

enable_testing()
foreach(t wire receiver sender queue link health tunnel)
  add_executable(${t}_test tests/${t}_test.cpp)
  target_link_libraries(${t}_test PRIVATE now_core)
  add_test(NAME ${t} COMMAND ${t}_test)
  set_tests_properties(${t} PROPERTIES LABELS now)
endforeach()
# The socket glue: headless, Unix sockets in a temporary directory.
add_executable(sockets_test tests/sockets_test.cpp)
target_link_libraries(sockets_test PRIVATE now_io)
add_test(NAME sockets COMMAND sockets_test)
set_tests_properties(sockets PROPERTIES LABELS now)
# The radio glue's own rules, without a radio.
add_executable(radio_test tests/radio_test.cpp)
target_link_libraries(radio_test PRIVATE now_io)
add_test(NAME radio COMMAND radio_test)
set_tests_properties(radio PROPERTIES LABELS now)
# The event lines' thread: headless, pipes.
add_executable(line_out_test tests/line_out_test.cpp)
target_link_libraries(line_out_test PRIVATE Threads::Threads)
add_test(NAME line_out COMMAND line_out_test)
set_tests_properties(line_out PROPERTIES LABELS now)
# D38: now_link_run runs again in-process and leaves no fd behind.
add_executable(now_link_test tests/now_link_test.cpp)
target_link_libraries(now_link_test PRIVATE now_link_lib)
add_test(NAME now_link COMMAND now_link_test)
set_tests_properties(now_link PROPERTIES LABELS now)
# now_link's loop as a ground on a fake radio. Its Adapter is defined twice, in
# the test and in now_io: the linker takes the test's, which comes first.
add_executable(ground_run_test tests/ground_run_test.cpp)
target_link_libraries(ground_run_test PRIVATE now_link_lib)
target_link_options(ground_run_test PRIVATE -Wl,--allow-multiple-definition)
add_test(NAME ground_run COMMAND ground_run_test)
add_test(NAME camera_run COMMAND ground_run_test camera)
set_tests_properties(ground_run camera_run PROPERTIES LABELS now)
# The state directory (D30/D31): headless, files in a temporary directory.
add_executable(state_test tests/state_test.cpp src/state.cpp)
target_link_libraries(state_test PRIVATE now_core)  # state.cpp: the modes (now/link.h)
add_test(NAME state COMMAND state_test)
set_tests_properties(state PROPERTIES LABELS now)
# What `now_link --capabilities` says, and the range rule (D47).
add_executable(capabilities_test tests/capabilities_test.cpp src/state.cpp)
target_link_libraries(capabilities_test PRIVATE now_core)
add_test(NAME capabilities COMMAND capabilities_test)
set_tests_properties(capabilities PROPERTIES LABELS now)
# A ground's rates and view-only reason on /live and /scan.
add_executable(ground_report_test tests/ground_report_test.cpp)
target_link_libraries(ground_report_test PRIVATE now_core)
add_test(NAME ground_report COMMAND ground_report_test)
set_tests_properties(ground_report PROPERTIES LABELS now)
# The ground apps' H.265 depacketizer.
add_executable(h265_depay_test tests/h265_depay_test.cpp)
target_link_libraries(h265_depay_test PRIVATE now_h265 now_fec)
add_test(NAME h265_depay COMMAND h265_depay_test)
set_tests_properties(h265_depay PROPERTIES LABELS now)
# The synced jump's state machine (D32), without the radio.
add_executable(jump_test tests/jump_test.cpp)
target_include_directories(jump_test PRIVATE include)
add_test(NAME jump COMMAND jump_test)
set_tests_properties(jump PROPERTIES LABELS now)
# The auto mode's rule (D46), without the radio.
add_executable(auto_rule_test tests/auto_rule_test.cpp)
target_include_directories(auto_rule_test PRIVATE include)
add_test(NAME auto_rule COMMAND auto_rule_test)
set_tests_properties(auto_rule PROPERTIES LABELS now)
# The scan's schedule and list (D31), without the radio.
add_executable(scan_test tests/scan_test.cpp src/state.cpp)
target_link_libraries(scan_test PRIVATE now_core)
add_test(NAME scan COMMAND scan_test)
set_tests_properties(scan PROPERTIES LABELS now)
add_executable(fec_test tests/fec_test.cpp)
target_link_libraries(fec_test PRIVATE now_fec)
add_test(NAME fec COMMAND fec_test)
set_tests_properties(fec PROPERTIES LABELS now)

# wbn_rc's framing, lock and UART queue, without a UART.
add_executable(rc_test tests/rc_test.cpp)
target_link_libraries(rc_test PRIVATE wbn_crsf)
add_test(NAME rc COMMAND rc_test)
set_tests_properties(rc PROPERTIES LABELS now)

# wbn_osd's parser, layout, atlas and blit, without an overlay.
add_executable(osd_test tests/osd_test.cpp)
target_link_libraries(osd_test PRIVATE wbn_osd_core)
add_test(NAME osd COMMAND osd_test)
set_tests_properties(osd PROPERTIES LABELS now)

# The settings page's CGI against a scratch root (needs python3 for JSON).
# wbn_venc's rule (D40), without sockets.
add_executable(venc_test tests/venc_test.cpp)
target_include_directories(venc_test PRIVATE src/venc)
target_link_libraries(venc_test PRIVATE now_core)
add_test(NAME venc COMMAND venc_test)
set_tests_properties(venc PROPERTIES LABELS now)
# wbn_venc itself against a stand-in venc and hand-sent statements.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME wbn_venc COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/wbn_venc_test.py $<TARGET_FILE:wbn_venc>)
  add_test(NAME wbn_venc_ctl COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/wbn_venc_test.py $<TARGET_FILE:wbn_venc> ctl)
  set_tests_properties(wbn_venc wbn_venc_ctl PROPERTIES LABELS now)
endif()
add_test(NAME settings_cgi COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/settings_cgi_test.sh)
add_test(NAME service_modes COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/service_modes_test.sh)
set_tests_properties(service_modes PROPERTIES LABELS now)
set_tests_properties(settings_cgi PROPERTIES LABELS now)
# Camera settings over the link (D51): the text, the power trial and wbn_set's rule, then
# wbn_set against stand-ins for now_link and venc, with the real settings CGI.
add_executable(set_test tests/set_test.cpp)
target_include_directories(set_test PRIVATE src src/set)
add_test(NAME set COMMAND set_test)
set_tests_properties(set PROPERTIES LABELS now)
if(Python3_Interpreter_FOUND)
  add_test(NAME wbn_set COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/wbn_set_test.py $<TARGET_FILE:wbn_set>)
  set_tests_properties(wbn_set PROPERTIES LABELS now)
endif()
add_test(NAME bundle COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/bundle_test.sh)
set_tests_properties(bundle PROPERTIES LABELS now)
find_program(BUSYBOX busybox)  # the camera's shell runs install.sh
if(BUSYBOX)
  add_test(NAME bundle_busybox COMMAND ${BUSYBOX} sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/bundle_test.sh)
  set_tests_properties(bundle_busybox PROPERTIES LABELS now)
endif()
# The page's passphrase -> key derivation against sha256sum (skipped without node).
add_test(NAME settings_page COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/settings_page_test.sh)
set_tests_properties(settings_page PROPERTIES LABELS now SKIP_RETURN_CODE 77)
# `ctest -L now`: devourer's own selftests are registered but never built here.
