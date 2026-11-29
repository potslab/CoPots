# CMake generated Testfile for 
# Source directory: /run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware
# Build directory: /run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(hg_core_tests "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host/hg_core_tests")
set_tests_properties(hg_core_tests PROPERTIES  _BACKTRACE_TRIPLES "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;35;add_test;/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;0;")
add_test(hg_copots_tests "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host/hg_copots_tests")
set_tests_properties(hg_copots_tests PROPERTIES  _BACKTRACE_TRIPLES "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;41;add_test;/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;0;")
add_test(hg_copots_codec_tests "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host/hg_copots_codec_tests")
set_tests_properties(hg_copots_codec_tests PROPERTIES  _BACKTRACE_TRIPLES "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;51;add_test;/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;0;")
add_test(hg_cores3_board_tests "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host/hg_cores3_board_tests")
set_tests_properties(hg_cores3_board_tests PROPERTIES  _BACKTRACE_TRIPLES "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;61;add_test;/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;0;")
add_test(hg_cjk_tests "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host/hg_cjk_tests")
set_tests_properties(hg_cjk_tests PROPERTIES  _BACKTRACE_TRIPLES "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;70;add_test;/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;0;")
add_test(hg_tailtiny_tests "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/build/host/hg_tailtiny_tests")
set_tests_properties(hg_tailtiny_tests PROPERTIES  _BACKTRACE_TRIPLES "/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;81;add_test;/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots-bench-sessions/sdk/firmware/CMakeLists.txt;0;")
subdirs("core")
