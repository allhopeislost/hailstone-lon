# The lon plugin for Hailstone: Legends of Norrath card packs over the card game service a server announces, shown in
# the chat window (/lon). C++ built against the client's plugin SDK (sdk/) alone. Built two ways:
#
# On its own, against a client checkout's sdk/ (the working way today):
#   cmake -S . -B build -DHAILSTONE_CLIENT_DIR=../hailstone-client && cmake --build build
# gives build/lon/: the library, the folder tools/make_addon.py packs for one platform, and build/lon_tests, the
# plugin's tests (ctest --test-dir build). -DHAILSTONE_LON_BUILD_TESTS=OFF leaves the tests out.
#
# Inside the client's tree (cloned as plugins/lon), once the client's CMakeLists.txt adds the folder as it adds
# plugins/nms (it does not today; docs/development.md "Building"), the client gets
#   lon                    the plugin, in build/hailstone/plugins/lon/
#   HAILSTONE_LON_LOGIC    the plugin's pure logic, to build into hailstone_tests
#   HAILSTONE_LON_TESTS    the plugin's tests, to add to hailstone_tests
#   HAILSTONE_LON_DIR      this folder's src/ (the include path for the tests)
#
# Layout: src/ the plugin's sources and headers, tests/ its tests, ui/modern/ the card window, docs/ for developers.

cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(hailstone_lon LANGUAGES CXX)
  set(HAILSTONE_CLIENT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../hailstone-client" CACHE PATH
      "A checkout of hailstone-client: its sdk/ is the only part the plugin is built against")
  if(NOT EXISTS ${HAILSTONE_CLIENT_DIR}/sdk/hailstone_plugin.h)
    message(FATAL_ERROR "No sdk/hailstone_plugin.h under HAILSTONE_CLIENT_DIR (${HAILSTONE_CLIENT_DIR})")
  endif()
  set(HAILSTONE_SDK_DIR ${HAILSTONE_CLIENT_DIR}/sdk)
  set(HAILSTONE_TREE_DIR ${CMAKE_BINARY_DIR}) # the plugin lands in build/lon/
  if(MSVC)
    set(HAILSTONE_WARNINGS /W4 /permissive- /utf-8)
  else()
    # The same flags the client builds its own plugins with (its CMakeLists.txt HAILSTONE_WARNINGS).
    set(HAILSTONE_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
        -Wno-missing-field-initializers)
  endif()
  set(HAILSTONE_LON_STANDALONE ON)
  option(HAILSTONE_LON_BUILD_TESTS "Build lon_tests, the plugin's own test runner" ON)
else()
  set(HAILSTONE_SDK_DIR ${PROJECT_SOURCE_DIR}/sdk)
  set(HAILSTONE_LON_STANDALONE OFF)
  set(HAILSTONE_LON_BUILD_TESTS OFF) # the client's hailstone_tests takes HAILSTONE_LON_TESTS instead
endif()

set(HAILSTONE_LON_ROOT ${CMAKE_CURRENT_SOURCE_DIR}) # this folder: src/, tests/, ui/
set(HAILSTONE_LON_DIR ${HAILSTONE_LON_ROOT}/src)   # the sources and headers; the tests include them from here
set(HAILSTONE_LON_LOGIC)
foreach(f lon_wire lon_collection lon_messages lon_inflate lon_rcc lon_carddata lon_carddetail lon_session
          lon_announce lon_redeem lon_text lon_view lon_artcache lon_finddir)
  list(APPEND HAILSTONE_LON_LOGIC ${HAILSTONE_LON_DIR}/${f}.cpp)
endforeach()
set(HAILSTONE_LON_TESTS)
foreach(f lon_wire_test lon_collection_test lon_messages_test lon_rcc_test lon_carddata_test lon_carddetail_test
          lon_session_test lon_fake_server lon_announce_test lon_text_test lon_view_test lon_artcache_test
          lon_collection_view_test lon_detail_view_test lon_redeem_test lon_finddir_test)
  list(APPEND HAILSTONE_LON_TESTS ${HAILSTONE_LON_ROOT}/tests/${f}.cpp)
endforeach()

# zlib: the card data records and some bundle files are deflated (lon_inflate). Inside the client's tree ZLIB::ZLIB
# already exists.
if(HAILSTONE_LON_STANDALONE AND NOT TARGET ZLIB::ZLIB)
  find_package(ZLIB REQUIRED)
endif()

# The plugin needs an SDK with the plugins' WebSockets (ws_open, added later in ABI 4). At run time an older client is
# still handled (HAILSTONE_HOST_HAS): it gets raw TCP only.
file(STRINGS ${HAILSTONE_SDK_DIR}/hailstone_plugin.h HAILSTONE_LON_SDK_WS REGEX "\\(\\*ws_open\\)")
if(NOT HAILSTONE_LON_SDK_WS)
  message(FATAL_ERROR "lon needs an sdk/hailstone_plugin.h with ws_open (the plugins' WebSockets); "
                      "${HAILSTONE_SDK_DIR} has none")
endif()

# The glue to the client: the plugin's exports and its transports over the client's sockets and WebSockets. They use
# the SDK's host table, so they stay out of HAILSTONE_LON_LOGIC and the tests.
add_library(lon MODULE ${HAILSTONE_LON_DIR}/lon_plugin.cpp ${HAILSTONE_LON_DIR}/lon_transport_host.cpp
                       ${HAILSTONE_LON_DIR}/lon_transport_ws.cpp ${HAILSTONE_LON_LOGIC})
target_include_directories(lon PRIVATE ${HAILSTONE_SDK_DIR} ${HAILSTONE_LON_DIR})
target_compile_features(lon PRIVATE cxx_std_20)
target_link_libraries(lon PRIVATE ZLIB::ZLIB)
target_compile_options(lon PRIVATE ${HAILSTONE_WARNINGS})
set_target_properties(lon PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
                                     LIBRARY_OUTPUT_DIRECTORY ${HAILSTONE_TREE_DIR}/plugins/lon$<0:>
                                     RUNTIME_OUTPUT_DIRECTORY ${HAILSTONE_TREE_DIR}/plugins/lon$<0:>)
if(HAILSTONE_LON_STANDALONE)
  set_target_properties(lon PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${HAILSTONE_TREE_DIR}/lon$<0:>
                                       RUNTIME_OUTPUT_DIRECTORY ${HAILSTONE_TREE_DIR}/lon$<0:>)
endif()
if(MSVC)
  target_compile_definitions(lon PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(APPLE)
  # The client loads a .dylib on macOS (its docs/plugins.md); CMake names a MODULE .so there.
  set_target_properties(lon PROPERTIES SUFFIX ".dylib")
endif()

# The card window's Lua (ui/<pack>/*.lua) goes beside the library: the client loads a plugin's windows from its own
# folder (the client's docs/plugins.md "Plugin windows"), and build/lon/ is the folder that is installed and packed.
# Only the Lua files are copied; the picture cache (ui/modern/cache/) is made at run time in the installed folder.
if(HAILSTONE_LON_STANDALONE)
  set(HAILSTONE_LON_OUT_DIR ${HAILSTONE_TREE_DIR}/lon)
else()
  set(HAILSTONE_LON_OUT_DIR ${HAILSTONE_TREE_DIR}/plugins/lon)
endif()
file(GLOB_RECURSE HAILSTONE_LON_UI_FILES CONFIGURE_DEPENDS RELATIVE ${HAILSTONE_LON_ROOT} ${HAILSTONE_LON_ROOT}/ui/*.lua)
set(HAILSTONE_LON_UI_OUTPUTS)
foreach(f ${HAILSTONE_LON_UI_FILES})
  get_filename_component(lon_ui_subdir ${f} DIRECTORY)
  add_custom_command(OUTPUT ${HAILSTONE_LON_OUT_DIR}/${f}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${HAILSTONE_LON_OUT_DIR}/${lon_ui_subdir}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${HAILSTONE_LON_ROOT}/${f} ${HAILSTONE_LON_OUT_DIR}/${f}
    DEPENDS ${HAILSTONE_LON_ROOT}/${f}
    VERBATIM)
  list(APPEND HAILSTONE_LON_UI_OUTPUTS ${HAILSTONE_LON_OUT_DIR}/${f})
endforeach()
add_custom_target(lon_ui DEPENDS ${HAILSTONE_LON_UI_OUTPUTS})
add_dependencies(lon lon_ui)

# cmake --install build --prefix <dir> --component lon
install(TARGETS lon LIBRARY DESTINATION plugins/lon COMPONENT lon EXCLUDE_FROM_ALL) # a MODULE is a LIBRARY
install(DIRECTORY ${HAILSTONE_LON_ROOT}/ui DESTINATION plugins/lon COMPONENT lon EXCLUDE_FROM_ALL
        FILES_MATCHING PATTERN "*.lua")

if(HAILSTONE_LON_BUILD_TESTS)
  # doctest at the commit the client pins (its cmake/Dependencies.cmake, v2.5.2). To build without the network, point
  # FETCHCONTENT_SOURCE_DIR_DOCTEST at a local copy, such as a client build's _deps/doctest-src.
  include(FetchContent)
  FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG 6804767ee637789db8a5cb281381cae98dc36906 # v2.5.2
    SYSTEM)
  set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(doctest)

  add_executable(lon_tests ${HAILSTONE_LON_ROOT}/tests/lon_tests_main.cpp ${HAILSTONE_LON_TESTS}
                           ${HAILSTONE_LON_LOGIC})
  # lon_wire.h reads and writes bytes with the SDK's hailstone_byte_io.h; the tests include the plugin's headers from
  # src/ and their own (tests/lon_fake_server.h) from beside them.
  target_include_directories(lon_tests PRIVATE ${HAILSTONE_SDK_DIR} ${HAILSTONE_LON_DIR})
  target_compile_features(lon_tests PRIVATE cxx_std_20)
  target_compile_options(lon_tests PRIVATE ${HAILSTONE_WARNINGS})
  target_link_libraries(lon_tests PRIVATE doctest::doctest ZLIB::ZLIB)
  # doctest otherwise forward-declares std::ostream, which MSVC's STL rejects when a CHECK prints a string.
  target_compile_definitions(lon_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
  if(MSVC)
    target_compile_definitions(lon_tests PRIVATE _CRT_SECURE_NO_WARNINGS) # std::getenv in the default.cln test
  endif()

  enable_testing()
  add_test(NAME lon_tests COMMAND lon_tests)
endif()

if(NOT HAILSTONE_LON_STANDALONE)
  set(HAILSTONE_LON_DIR ${HAILSTONE_LON_DIR} PARENT_SCOPE)
  set(HAILSTONE_LON_LOGIC ${HAILSTONE_LON_LOGIC} PARENT_SCOPE)
  set(HAILSTONE_LON_TESTS ${HAILSTONE_LON_TESTS} PARENT_SCOPE)
endif()
