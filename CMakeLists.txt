cmake_minimum_required(VERSION 3.22)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/version" KARABINER_VERSION_RAW LIMIT_COUNT 1)
string(STRIP "${KARABINER_VERSION_RAW}" VERSION)

project(Karabiner-Elements VERSION ${VERSION} LANGUAGES C CXX)

if(NOT UNIX OR APPLE)
  message(FATAL_ERROR "CMakeLists.txt is intended for Linux builds. On macOS, use the Makefile / Xcode projects.")
endif()

include(GNUInstallDirs)
include(CTest)

option(KARABINER_BUILD_TESTS "Build Linux unit tests" ON)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBEVDEV REQUIRED IMPORTED_TARGET libevdev)
pkg_check_modules(LIBUDEV REQUIRED IMPORTED_TARGET libudev)

# Generate karabiner_version.h in build directory
set(GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
file(MAKE_DIRECTORY "${GENERATED_INCLUDE_DIR}")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/src/share/karabiner_version.h.in"
  "${GENERATED_INCLUDE_DIR}/karabiner_version.h"
  @ONLY
)

# Vendored duktape static library
add_library(krbn_duktape STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-src/duktape.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-2.7.0/extras/console/duk_console.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-2.7.0/extras/module-node/duk_module_node.c"
)
target_include_directories(krbn_duktape PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-src"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-2.7.0/extras/console"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-2.7.0/extras/module-node"
)
set_target_properties(krbn_duktape PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Vendored spdlog static library
add_library(krbn_spdlog STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/async.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/bundled_fmtlib_format.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/cfg.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/color_sinks.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/file_sinks.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/spdlog.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/src/spdlog/stdout_sinks.cpp"
)
target_compile_definitions(krbn_spdlog PUBLIC SPDLOG_COMPILED_LIB)
target_include_directories(krbn_spdlog PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/include"
)
set_target_properties(krbn_spdlog PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Common interface target for all Linux Karabiner binaries & tests
add_library(krbn_common INTERFACE)
target_include_directories(krbn_common INTERFACE
  "${GENERATED_INCLUDE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/compat/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/share"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/apps/CoreService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/apps/ConsoleUserServer/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/vendor/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/duktape-src"
)
target_compile_definitions(krbn_common INTERFACE
  ASIO_STANDALONE
  ASIO_NO_DEPRECATED
)
target_compile_options(krbn_common INTERFACE
  -Wall
  -Wextra
  -Wno-unused-parameter
  -Wno-missing-field-initializers
  -Wno-unknown-pragmas
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-changes-meaning>
)
target_link_libraries(krbn_common INTERFACE
  krbn_duktape
  krbn_spdlog
  Threads::Threads
)

# 1. karabiner-core-service (daemon + --agent)
add_executable(karabiner-core-service
  "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/core_service/main.cpp"
)
target_link_libraries(karabiner-core-service PRIVATE
  krbn_common
  PkgConfig::LIBEVDEV
  PkgConfig::LIBUDEV
)

# 2. karabiner-console-user-server
add_executable(karabiner-console-user-server
  "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/console_user_server/main.cpp"
)
target_link_libraries(karabiner-console-user-server PRIVATE
  krbn_common
)

# 3. karabiner-multitouch-extension
add_executable(karabiner-multitouch-extension
  "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/multitouch_extension/main.cpp"
)
target_link_libraries(karabiner-multitouch-extension PRIVATE
  krbn_common
  PkgConfig::LIBEVDEV
)

# 4. karabiner_cli
add_executable(karabiner_cli
  "${CMAKE_CURRENT_SOURCE_DIR}/src/bin/cli/src/main.cpp"
)
target_link_libraries(karabiner_cli PRIVATE
  krbn_common
)

# 5. libkarabiner_gui_bridge.so (shared library for GTK4/Libadwaita GUI)
add_library(karabiner_gui_bridge SHARED
  "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/gui/bridge/karabiner_gui_bridge.cpp"
)
target_link_libraries(karabiner_gui_bridge PRIVATE
  krbn_common
)

# Install rules (FHS / GNUInstallDirs compatible for Ubuntu .deb and Arch/Omarchy PKGBUILD)
install(TARGETS
  karabiner-core-service
  karabiner-console-user-server
  karabiner-multitouch-extension
  karabiner_cli
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(TARGETS karabiner_gui_bridge
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/karabiner-elements"
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/gui/karabiner_gui"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/karabiner-elements"
  PATTERN "__pycache__" EXCLUDE
  PATTERN "*.pyc" EXCLUDE
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/apps/localization/Resources/"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/karabiner-elements/localization"
)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/apps/SettingsWindow/Resources/simple_modifications.json"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/karabiner-elements"
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/linux/desktop/gnome-shell-extension/karabiner-helper@pqrs.org"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions"
)

# Unit Tests
if(KARABINER_BUILD_TESTS AND BUILD_TESTING)
  add_executable(test_linux_port
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/linux/test_linux_port.cpp"
  )
  target_link_libraries(test_linux_port PRIVATE krbn_common)
  add_test(NAME test_linux_port COMMAND test_linux_port)

  function(add_krbn_core_test TEST_NAME TEST_DIR)
    add_executable(test_${TEST_NAME}
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/src/${TEST_DIR}/src/test.cpp"
    )
    target_include_directories(test_${TEST_NAME} PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/src/${TEST_DIR}/src"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/src/share"
    )
    target_link_libraries(test_${TEST_NAME} PRIVATE krbn_common)
    add_test(NAME test_${TEST_NAME}
      COMMAND test_${TEST_NAME}
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tests/src/${TEST_DIR}"
    )
  endfunction()

  add_krbn_core_test(modifier_flag_manager modifier_flag_manager)
  add_krbn_core_test(pointing_button_manager pointing_button_manager)
  add_krbn_core_test(pressed_keys_manager pressed_keys_manager)
  add_krbn_core_test(duktape_utility duktape_utility)
  add_krbn_core_test(exprtk_utility exprtk_utility)
  add_krbn_core_test(hidpp hidpp)
  add_krbn_core_test(json_utility json_utility)
  add_krbn_core_test(manipulator_basic manipulator_basic)
  add_krbn_core_test(manipulator_conditions manipulator_conditions)
  add_krbn_core_test(core_configuration core_configuration)
endif()
