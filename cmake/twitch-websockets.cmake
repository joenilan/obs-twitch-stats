# Qt WebSockets is not part of the pinned OBS Qt dependency bundle. Build only
# that module against the exact Qt selected by OBS, in a separate CMake project.
include_guard(GLOBAL)

option(TWITCH_STATS_BOOTSTRAP_WEBSOCKETS "Build missing Qt WebSockets from official matching sources" ON)
option(TWITCH_STATS_FORCE_WEBSOCKETS_BOOTSTRAP "Build Qt WebSockets even when an installed module exists" OFF)
set(TWITCH_STATS_DEPENDENCY_JOBS "2" CACHE STRING "Parallel jobs for the small Qt WebSockets dependency build")
set(TWITCH_STATS_WEBSOCKETS_SOURCE_ARCHIVE "" CACHE FILEPATH "Optional local matching Qt WebSockets source archive")
set(TWITCH_STATS_WEBSOCKETS_SHA256 "" CACHE STRING "Optional expected SHA256 for the Qt WebSockets source archive")

function(_twitch_stats_download url destination)
  file(DOWNLOAD "${url}" "${destination}" TLS_VERIFY ON TIMEOUT 120 INACTIVITY_TIMEOUT 30 STATUS _status)
  list(GET _status 0 _code)
  list(GET _status 1 _message)
  if(NOT _code EQUAL 0)
    message(FATAL_ERROR "Qt WebSockets download failed: ${_message}\nURL: ${url}\nUse TWITCH_STATS_WEBSOCKETS_SOURCE_ARCHIVE and TWITCH_STATS_WEBSOCKETS_SHA256 for an offline build.")
  endif()
endfunction()

function(_twitch_stats_websockets_sources out_source out_archive)
  set(_version "${Qt6Core_VERSION}")
  if(NOT _version MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
    message(FATAL_ERROR "An exact stable Qt6Core_VERSION is required, got '${_version}'")
  endif()
  set(_series "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
  set(_filename "qtwebsockets-everywhere-src-${_version}.tar.xz")
  set(_url "https://download.qt.io/archive/qt/${_series}/${_version}/submodules/${_filename}")
  set(_cache "${CMAKE_BINARY_DIR}/_deps/qtwebsockets-${_version}")
  file(MAKE_DIRECTORY "${_cache}")

  set(_sha "${TWITCH_STATS_WEBSOCKETS_SHA256}")
  if(NOT _sha)
    # Verified against Qt's published checksums for our validated/pinned versions.
    if(_version STREQUAL "6.8.2")
      set(_sha "919df562ba3446c8393992d112085ad2d96d23aaf802b1cd7a30bf3ba2fe8cbe")
    elseif(_version STREQUAL "6.8.3")
      set(_sha "fc6310c1b12d6e22a31062727aa6574ed69239d036c8a4247b3b089902709b11")
    else()
      _twitch_stats_download("${_url}.sha256" "${_cache}/${_filename}.sha256")
      file(READ "${_cache}/${_filename}.sha256" _checksum_text)
      string(REGEX MATCH "^[a-fA-F0-9]+" _sha "${_checksum_text}")
    endif()
  endif()
  string(LENGTH "${_sha}" _sha_length)
  if(NOT _sha_length EQUAL 64 OR NOT _sha MATCHES "^[a-fA-F0-9]+$")
    message(FATAL_ERROR "Qt WebSockets requires a valid 64-digit SHA256 checksum")
  endif()
  string(TOLOWER "${_sha}" _sha)

  if(TWITCH_STATS_WEBSOCKETS_SOURCE_ARCHIVE)
    get_filename_component(_archive "${TWITCH_STATS_WEBSOCKETS_SOURCE_ARCHIVE}" ABSOLUTE)
    if(NOT EXISTS "${_archive}")
      message(FATAL_ERROR "Qt WebSockets source archive does not exist: ${_archive}")
    endif()
  else()
    set(_archive "${_cache}/${_filename}")
    if(NOT EXISTS "${_archive}")
      message(STATUS "Downloading Qt WebSockets ${_version}")
      _twitch_stats_download("${_url}" "${_archive}")
    endif()
  endif()
  file(SHA256 "${_archive}" _actual_sha)
  if(NOT _actual_sha STREQUAL _sha)
    message(FATAL_ERROR "Qt WebSockets source SHA256 mismatch. Expected ${_sha}; found ${_actual_sha}. Remove the incomplete archive and retry: ${_archive}")
  endif()

  set(_source "${_cache}/source/qtwebsockets-everywhere-src-${_version}")
  set(_stamp "${_cache}/source.sha256")
  set(_previous_sha "")
  if(EXISTS "${_stamp}")
    file(READ "${_stamp}" _previous_sha)
  endif()
  if(NOT EXISTS "${_source}/CMakeLists.txt" OR NOT _previous_sha STREQUAL _sha)
    file(MAKE_DIRECTORY "${_cache}/source")
    file(ARCHIVE_EXTRACT INPUT "${_archive}" DESTINATION "${_cache}/source")
    file(WRITE "${_stamp}" "${_sha}")
  endif()
  if(NOT EXISTS "${_source}/.cmake.conf")
    message(FATAL_ERROR "Expected Qt source layout was not found in ${_archive}")
  endif()
  file(READ "${_source}/.cmake.conf" _module_config)
  if(NOT _module_config MATCHES "QT_REPO_MODULE_VERSION[ \t]+\"${_version}\"")
    message(FATAL_ERROR "Qt WebSockets source version does not match Qt Core ${_version}")
  endif()
  set_property(GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_URL "${_url}")
  set_property(GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_SHA256 "${_sha}")
  set_property(GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_DIR "${_source}")
  set_property(GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_FILE "${_archive}")
  set(${out_source} "${_source}" PARENT_SCOPE)
  set(${out_archive} "${_archive}" PARENT_SCOPE)
endfunction()

function(_twitch_stats_run_dependency label log_file)
  message(STATUS "${label}")
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE _result OUTPUT_FILE "${log_file}" ERROR_FILE "${log_file}")
  if(NOT _result EQUAL 0)
    file(READ "${log_file}" _output)
    string(LENGTH "${_output}" _length)
    if(_length GREATER 6000)
      math(EXPR _start "${_length} - 6000")
      string(SUBSTRING "${_output}" ${_start} -1 _output)
    endif()
    message(FATAL_ERROR "${label} failed (${_result}). Full log: ${log_file}\n${_output}")
  endif()
endfunction()

# Call after find_package(Qt6 ... COMPONENTS Core Gui Widgets Network).
function(twitch_stats_require_websockets)
  if(NOT TARGET Qt6::Core OR NOT TARGET Qt6::Network)
    message(FATAL_ERROR "Find Qt6 Core and Network before twitch_stats_require_websockets()")
  endif()
  if(NOT TWITCH_STATS_FORCE_WEBSOCKETS_BOOTSTRAP)
    find_package(Qt6WebSockets ${Qt6Core_VERSION} EXACT QUIET CONFIG GLOBAL)
    if(TARGET Qt6::WebSockets)
      message(STATUS "Using installed Qt WebSockets ${Qt6Core_VERSION}")
      return()
    endif()
  elseif(TARGET Qt6::WebSockets)
    message(FATAL_ERROR "Forced Qt WebSockets bootstrap must run before any WebSockets target is imported")
  endif()
  if(NOT TWITCH_STATS_BOOTSTRAP_WEBSOCKETS)
    message(FATAL_ERROR "Qt WebSockets ${Qt6Core_VERSION} is missing. Enable TWITCH_STATS_BOOTSTRAP_WEBSOCKETS or install the exact matching development module.")
  endif()
  if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Automatic Qt WebSockets bootstrap currently supports native builds only")
  endif()
  if(NOT TWITCH_STATS_DEPENDENCY_JOBS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "TWITCH_STATS_DEPENDENCY_JOBS must be a positive integer")
  endif()

  get_filename_component(_qt_cmake "${Qt6Core_DIR}/.." ABSOLUTE)
  set(_toolchain "${_qt_cmake}/Qt6/qt.toolchain.cmake")
  if(NOT EXISTS "${_toolchain}" OR NOT EXISTS "${_qt_cmake}/Qt6BuildInternals/Qt6BuildInternalsConfig.cmake")
    message(FATAL_ERROR "The selected Qt needs its toolchain, BuildInternals and Core/Network private development headers to build WebSockets. Qt package: ${_qt_cmake}")
  endif()

  _twitch_stats_websockets_sources(_source _archive)
  # Version and compiler/prefix identity prevent reuse against another Qt build.
  string(SHA256 _identity "${Qt6Core_VERSION}|${Qt6Core_DIR}|${CMAKE_GENERATOR}|${CMAKE_GENERATOR_PLATFORM}|${CMAKE_GENERATOR_TOOLSET}|${CMAKE_CXX_COMPILER}|${CMAKE_SIZEOF_VOID_P}")
  string(SUBSTRING "${_identity}" 0 12 _identity)
  set(_base "${CMAKE_BINARY_DIR}/_deps/qtwebsockets-${Qt6Core_VERSION}/${_identity}")
  set(_build "${_base}/build")
  set(_install "${_base}/install")
  file(MAKE_DIRECTORY "${_base}")

  set(_configure
      "${CMAKE_COMMAND}" -S "${_source}" -B "${_build}" -G "${CMAKE_GENERATOR}"
      "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${_toolchain}"
      "-DCMAKE_INSTALL_PREFIX:PATH=${_install}"
      "-DQt6_DIR:PATH=${_qt_cmake}/Qt6"
      "-DQt6Core_DIR:PATH=${Qt6Core_DIR}"
      "-DQt6Network_DIR:PATH=${Qt6Network_DIR}"
      -DCMAKE_BUILD_TYPE:STRING=Release -DCMAKE_CONFIGURATION_TYPES:STRING=Release
      -DINSTALL_LIBDIR:STRING=lib -DINSTALL_BINDIR:STRING=bin
      -DQT_BUILD_EXAMPLES:BOOL=OFF -DQT_BUILD_TESTS:BOOL=OFF
      -DQT_BUILD_BENCHMARKS:BOOL=OFF -DQT_BUILD_MANUAL_TESTS:BOOL=OFF
      -DCMAKE_DISABLE_FIND_PACKAGE_Qt6Quick:BOOL=ON
      -DCMAKE_DISABLE_FIND_PACKAGE_Qt6QuickTest:BOOL=ON
      -DQT_BUILD_DOCS:BOOL=OFF -DBUILD_WITH_PCH:BOOL=OFF)
  if(CMAKE_GENERATOR_PLATFORM)
    list(APPEND _configure -A "${CMAKE_GENERATOR_PLATFORM}")
  endif()
  if(CMAKE_GENERATOR_TOOLSET)
    list(APPEND _configure -T "${CMAKE_GENERATOR_TOOLSET}")
  endif()
  if(NOT CMAKE_GENERATOR MATCHES "Visual Studio")
    list(APPEND _configure "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
                           "-DCMAKE_CXX_COMPILER:FILEPATH=${CMAKE_CXX_COMPILER}")
  endif()
  _twitch_stats_run_dependency("Configuring Qt WebSockets ${Qt6Core_VERSION}" "${_base}/configure.log" ${_configure})
  _twitch_stats_run_dependency("Building Qt WebSockets ${Qt6Core_VERSION}" "${_base}/build.log"
      "${CMAKE_COMMAND}" --build "${_build}" --config Release --parallel "${TWITCH_STATS_DEPENDENCY_JOBS}")
  _twitch_stats_run_dependency("Installing Qt WebSockets into the build cache" "${_base}/install.log"
      "${CMAKE_COMMAND}" --install "${_build}" --config Release --prefix "${_install}")

  # Qt retains the selected installation's layout (for example Debian's
  # lib/x86_64-linux-gnu), even when INSTALL_LIBDIR is supplied by the caller.
  file(GLOB_RECURSE _package_configs LIST_DIRECTORIES FALSE "${_install}/*/Qt6WebSocketsConfig.cmake")
  list(LENGTH _package_configs _package_count)
  if(NOT _package_count EQUAL 1)
    message(FATAL_ERROR "Expected one installed Qt WebSockets package, found ${_package_count} under ${_install}")
  endif()
  list(GET _package_configs 0 _package_config)
  get_filename_component(_package_dir "${_package_config}" DIRECTORY)
  set(Qt6WebSockets_DIR "${_package_dir}" CACHE PATH "Matching local Qt WebSockets module" FORCE)
  find_package(Qt6WebSockets ${Qt6Core_VERSION} EXACT REQUIRED CONFIG GLOBAL
      PATHS "${Qt6WebSockets_DIR}" NO_DEFAULT_PATH)
  # The plugin uses a release ABI for Release and RelWithDebInfo. Debug OBS/Qt
  # requires a separate matching dependency build and is intentionally not mapped.
  set_property(TARGET Qt6::WebSockets PROPERTY MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release)
  set_property(TARGET Qt6::WebSockets PROPERTY MAP_IMPORTED_CONFIG_MINSIZEREL Release)
endfunction()

# Call once for the OBS MODULE target, after set_target_properties_plugin().
function(twitch_stats_install_websockets target)
  if(NOT WIN32)
    return()
  endif()
  if(NOT TARGET "${target}" OR NOT TARGET Qt6::WebSockets)
    message(FATAL_ERROR "Plugin and Qt6::WebSockets targets are required for packaging")
  endif()
  get_target_property(_type Qt6::WebSockets TYPE)
  if(NOT _type STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "The Windows package expects a shared Qt WebSockets module")
  endif()

  # OBS loads dependent DLLs from the plugin's own directory. Ship only the
  # missing module: Qt Core/Gui/Widgets/Network must come from the OBS host.
  install(FILES "$<TARGET_FILE:Qt6::WebSockets>" DESTINATION "${target}/bin/64bit")
  add_custom_command(TARGET "${target}" POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:Qt6::WebSockets>" "$<TARGET_FILE_DIR:${target}>"
      VERBATIM)
  file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/twitch-stats-runtime-$<CONFIG>.txt"
      CONTENT "qt_version=${Qt6Core_VERSION}\nqt_core=$<TARGET_FILE:Qt6::Core>\nqt_network=$<TARGET_FILE:Qt6::Network>\nqt_websockets=$<TARGET_FILE:Qt6::WebSockets>\n")

  # Keep corresponding module source and notices with the redistributed DLL.
  get_property(_source GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_DIR)
  if(NOT _source)
    _twitch_stats_websockets_sources(_source _archive)
  endif()
  get_property(_archive GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_FILE)
  get_property(_url GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_URL)
  get_property(_sha GLOBAL PROPERTY TWITCH_STATS_WEBSOCKETS_SOURCE_SHA256)
  set(_notice "${CMAKE_BINARY_DIR}/Qt-WebSockets-NOTICE.txt")
  file(WRITE "${_notice}" "Qt WebSockets ${Qt6Core_VERSION}\nCopyright (C) The Qt Company Ltd. and contributors.\nDistributed as a shared library under the GNU Lesser General Public License v3.\nQt WebSockets is separate from the OBS plugin. Its license texts and unmodified source archive are included here.\nOfficial source: ${_url}\nSHA256: ${_sha}\nThe module is built with its standard CMake project against the selected matching Qt Core/Network installation, with tests, examples and Quick disabled.\nBuild helper: cmake/twitch-websockets.cmake in the plugin source package.\n")
  install(FILES "${_notice}" "${_archive}" DESTINATION "${target}/data/third-party/qt-websockets")
  install(DIRECTORY "${_source}/LICENSES/" DESTINATION "${target}/data/third-party/qt-websockets/LICENSES")
endfunction()
