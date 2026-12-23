cmake_minimum_required(VERSION 3.20)
project(JS8Modem LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(GNUInstallDirs)

set(JS8MODEM_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/JS8Core" CACHE PATH "Path to pinned JS8Core source")
if(NOT EXISTS "${JS8MODEM_CORE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "JS8Core source is missing. Initialize the third_party/JS8Core submodule or set JS8MODEM_CORE_DIR.")
endif()

# The upstream project includes its own CTest targets. Keep them out of this build.
set(BUILD_TESTING OFF CACHE BOOL "Build upstream tests" FORCE)
add_subdirectory("${JS8MODEM_CORE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/js8core" EXCLUDE_FROM_ALL)

add_library(js8modem_support STATIC src/config.cpp src/log.cpp)
target_include_directories(js8modem_support PUBLIC include)
target_compile_features(js8modem_support PUBLIC cxx_std_20)

find_package(PkgConfig REQUIRED)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
pkg_check_modules(HAMLIB REQUIRED IMPORTED_TARGET hamlib)
if(HAMLIB_VERSION VERSION_LESS 4.0 OR HAMLIB_VERSION VERSION_GREATER_EQUAL 5.0)
  message(FATAL_ERROR "JS8Modem requires Hamlib 4.x")
endif()

add_library(js8modem_hardware STATIC src/alsa_audio.cpp src/hamlib_device.cpp src/rig_control.cpp)
target_link_libraries(js8modem_hardware PUBLIC js8modem_support js8core::js8core
  PRIVATE PkgConfig::ALSA PkgConfig::HAMLIB)

add_executable(js8modem src/main.cpp)
target_link_libraries(js8modem PRIVATE js8modem_hardware)

option(JS8MODEM_BUILD_TESTS "Build focused offline JS8Modem tests" OFF)
if(JS8MODEM_BUILD_TESTS)
  enable_testing()
  add_executable(js8modem-config-test tests/config_test.cpp)
  target_link_libraries(js8modem-config-test PRIVATE js8modem_support)
  add_executable(js8modem-hamlib-test tests/hamlib_dummy_test.cpp)
  target_link_libraries(js8modem-hamlib-test PRIVATE js8modem_hardware)
  add_test(NAME hamlib-dummy COMMAND js8modem-hamlib-test)
  add_executable(js8modem-rig-test tests/rig_test.cpp)
  target_link_libraries(js8modem-rig-test PRIVATE js8modem_hardware)
  add_test(NAME rig-simulation COMMAND js8modem-rig-test)
  add_executable(js8modem-audio-test tests/audio_test.cpp)
  target_link_libraries(js8modem-audio-test PRIVATE js8modem_hardware)
  add_test(NAME audio-null COMMAND js8modem-audio-test)
  set_tests_properties(audio-null PROPERTIES ENVIRONMENT
    "ALSA_CONFIG_PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/alsa-null.conf")
  add_test(NAME config COMMAND js8modem-config-test "${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME cli-help COMMAND js8modem --help)
  add_test(NAME cli-config COMMAND js8modem --config "${CMAKE_CURRENT_SOURCE_DIR}/config/js8modem.conf" --check-config)
endif()

install(TARGETS js8modem RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES config/js8modem.conf DESTINATION /etc/js8modem)
install(FILES packaging/systemd/js8modem.service DESTINATION lib/systemd/system)
install(FILES README.md docs/INSTALL.md docs/CONFIGURATION.md docs/HARDWARE.md docs/THIRD_PARTY_NOTICES.txt LICENSE
  DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/js8modem")

install(FILES "${JS8MODEM_CORE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/js8modem" RENAME JS8Core-LICENSE)
install(FILES "${JS8MODEM_CORE_DIR}/NOTICE" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/js8modem" RENAME JS8Core-NOTICE)

# A Debian package needs a version. Supply one explicitly when packaging.
set(JS8MODEM_PACKAGE_VERSION "" CACHE STRING "Explicit Debian package version")
if(JS8MODEM_PACKAGE_VERSION)
  if(NOT JS8MODEM_PACKAGE_VERSION MATCHES "^[0-9][A-Za-z0-9.+~-]*$")
    message(FATAL_ERROR "Invalid JS8MODEM_PACKAGE_VERSION")
  endif()
  set(CPACK_GENERATOR DEB)
  set(CPACK_PACKAGE_NAME js8modem)
  set(CPACK_PACKAGE_VERSION "${JS8MODEM_PACKAGE_VERSION}")
  set(CPACK_PACKAGE_CONTACT "Chris Molnar <cmolnar65@users.noreply.github.com>")
  set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Headless JS8 software modem")
  set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Chris Molnar")
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6, libgcc-s1, libstdc++6")
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/conffiles;${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/postinst;${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/postrm")
  include(CPack)
endif()
