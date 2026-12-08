cmake_minimum_required(VERSION 3.16)

project(netmatch VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  set(NETMATCH_TOP_LEVEL ON)
else()
  set(NETMATCH_TOP_LEVEL OFF)
endif()

option(NETMATCH_BUILD_TESTS "Build netmatch's tests" ${NETMATCH_TOP_LEVEL})
option(NETMATCH_BUILD_TOOLS "Build netmatch-validate" ${NETMATCH_TOP_LEVEL})
option(NETMATCH_INSTALL "Generate netmatch's install target" ${NETMATCH_TOP_LEVEL})

# JSON: picojson. Use the host project's when it already has one, so there is one copy in the
# program; else the copy in third_party/.
option(NETMATCH_USE_BUNDLED_PICOJSON "Use third_party/picojson even if a picojson target exists" OFF)
if(NOT NETMATCH_USE_BUNDLED_PICOJSON AND TARGET picojson::picojson)
  set(NETMATCH_PICOJSON_TARGET picojson::picojson)
elseif(NOT NETMATCH_USE_BUNDLED_PICOJSON AND TARGET picojson)
  set(NETMATCH_PICOJSON_TARGET picojson)
else()
  add_library(netmatch_picojson INTERFACE)
  target_include_directories(netmatch_picojson SYSTEM INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/picojson>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/netmatch/third_party/picojson>
  )
  set(NETMATCH_PICOJSON_TARGET netmatch_picojson)
  set(NETMATCH_BUNDLED_PICOJSON ON)
endif()

add_library(netmatch STATIC
  src/json.cpp
  src/types.cpp
  src/connect_code.cpp
  src/codec.cpp
  src/compat.cpp
  src/matcher.cpp
  src/searcher.cpp
  src/mesh.cpp
  src/random.cpp
)
add_library(netmatch::netmatch ALIAS netmatch)

target_include_directories(netmatch PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(netmatch PUBLIC cxx_std_17)
target_link_libraries(netmatch PUBLIC ${NETMATCH_PICOJSON_TARGET})
if(WIN32)
  target_link_libraries(netmatch PRIVATE bcrypt)  # BCryptGenRandom, for tokens and ids
endif()
set_target_properties(netmatch PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
  target_compile_options(netmatch PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(netmatch PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
endif()

if(NETMATCH_BUILD_TESTS)
  enable_testing()
  add_executable(netmatch_tests
    tests/test_main.cpp
    tests/json_test.cpp
    tests/codec_test.cpp
    tests/compat_test.cpp
    tests/matcher_test.cpp
    tests/searcher_test.cpp
    tests/vectors_test.cpp
    tests/mesh_test.cpp
  )
  target_link_libraries(netmatch_tests PRIVATE netmatch::netmatch)
  target_compile_definitions(netmatch_tests PRIVATE
    NETMATCH_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/vectors")
  if(MSVC)
    target_compile_options(netmatch_tests PRIVATE /W4 /permissive- /utf-8)
  endif()
  add_test(NAME netmatch_tests COMMAND netmatch_tests)
endif()

if(NETMATCH_BUILD_TOOLS)
  add_executable(netmatch-validate tools/netmatch_validate.cpp)
  target_link_libraries(netmatch-validate PRIVATE netmatch::netmatch)
endif()

if(NETMATCH_INSTALL)
  include(CMakePackageConfigHelpers)
  if(NETMATCH_BUNDLED_PICOJSON)
    install(TARGETS netmatch_picojson EXPORT netmatchTargets)
    install(FILES third_party/picojson/picojson.h
      DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/netmatch/third_party/picojson)
  else()
    message(WARNING "netmatch links the host's ${NETMATCH_PICOJSON_TARGET}: installing netmatch needs "
                    "that target exported too, or configure with NETMATCH_USE_BUNDLED_PICOJSON=ON.")
  endif()
  install(TARGETS netmatch EXPORT netmatchTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT netmatchTargets NAMESPACE netmatch::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/netmatch)
  configure_package_config_file(cmake/netmatchConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/netmatchConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/netmatch)
  write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/netmatchConfigVersion.cmake
    COMPATIBILITY SameMinorVersion)
  install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/netmatchConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/netmatchConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/netmatch)
  # The language-neutral contract, for implementations in other languages to test against.
  install(DIRECTORY schema/ DESTINATION ${CMAKE_INSTALL_DATADIR}/netmatch/schema)
  install(DIRECTORY vectors/ DESTINATION ${CMAKE_INSTALL_DATADIR}/netmatch/vectors)
  install(FILES README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
endif()
