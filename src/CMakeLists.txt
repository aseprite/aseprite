# Aseprite
# Copyright (C) 2019-present  Igara Studio S.A.
# Copyright (C) 2001-2018  David Capello

######################################################################
# Compiler-specific flags

if(UNIX)
  # All warnings except for switch cases with missing enum items
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wno-switch")

  # Prefer C++17 [[fallthrough]] attribute
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wimplicit-fallthrough")
endif()

if(MSVC)
  # As Skia is compiled with /GL flag (whole program optimization),
  # the linker prefer a /LTCG parameter to improve link times.
  if(LAF_BACKEND STREQUAL "skia")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /LTCG")
  endif()
else()
  # Disable warnings about signed/unsigned comparison.
  # TODO we should remove this (or move it to laf-base)
  add_definitions(-Wno-sign-compare)
endif()

if(WIN32)
  # Needed to include icons in win32 .rc file
  include_directories(..)
endif()

######################################################################
# With static libcurl

if(REQUIRE_CURL AND NOT USE_SHARED_CURL AND CURL_STATICLIB)
  add_definitions(-DCURL_STATICLIB)
endif()

######################################################################
# Aseprite Libraries (in preferred order to be built)

# Disable observable tests
set(OBSERVABLE_TESTS OFF CACHE BOOL "Compile observable tests")
set(OBSERVABLE_FAST_LIST ON CACHE BOOL "Use fast list (non-thread safe) instead of safe (thread-safe) one by default")
add_subdirectory(observable)
include_directories(observable)

# Disable undo tests
set(UNDO_TESTS OFF CACHE BOOL "Compile undo tests")
add_subdirectory(undo)

add_subdirectory(cfg)
add_subdirectory(doc)
add_subdirectory(view)
add_subdirectory(filters)
add_subdirectory(fixmath)
add_subdirectory(flic)
if(ENABLE_PSD)
  add_subdirectory(psd)
endif()
add_subdirectory(tga)
add_subdirectory(render)
add_subdirectory(dio)
add_subdirectory(ui)
add_subdirectory(ver)

if(REQUIRE_CURL)
  add_subdirectory(net)
endif()

# We need the updater library to check for updates (when
# ENABLE_UPDATER) or for the app.os object (ENABLE_SCRIPTING).
add_subdirectory(updater)

if(GEN_EXE)
  add_executable(gen IMPORTED)
  set_target_properties(gen PROPERTIES IMPORTED_LOCATION ${GEN_EXE})
  set(GEN_DEP)
else()
  add_subdirectory(gen)
  set(GEN_EXE ${CMAKE_BINARY_DIR}/bin/gen)
  set(GEN_DEP gen)
endif()

if(ENABLE_STEAM)
  add_subdirectory(steam)
endif()

if(ENABLE_DESKTOP_INTEGRATION)
  add_subdirectory(desktop)
endif()

add_subdirectory(app)

######################################################################
# Output bin/data/ directory where we are going to copy data files

set(ORIGINAL_DATA_OUTPUT_DIR ${CMAKE_BINARY_DIR}/bin/data)
if(ENABLE_ASEPRITE_EXE AND APPLE)
  set(DATA_OUTPUT_DIR ${CMAKE_BINARY_DIR}/bin/Aseprite.app/Contents/Resources/data)
else()
  set(DATA_OUTPUT_DIR ${ORIGINAL_DATA_OUTPUT_DIR})
endif()

######################################################################
# Clone "strings" repo with translations into bin/data/strings.git

if(ENABLE_I18N_STRINGS)
  include(FetchContent)
  find_package(Git)
  if(GIT_FOUND)
    FetchContent_Declare(
      clone_strings
      GIT_REPOSITORY    https://github.com/aseprite/strings.git
      GIT_TAG           origin/main
      SOURCE_DIR        ${DATA_OUTPUT_DIR}/strings.git
      CONFIGURE_COMMAND ""
      BUILD_COMMAND     ""
      INSTALL_COMMAND   ""
      TEST_COMMAND      "")
    FetchContent_MakeAvailable(clone_strings)
    add_custom_target(clone_strings DEPENDS clone_strings)
  else()
    add_custom_target(clone_strings)
  endif()
else()
  add_custom_target(clone_strings)
endif()

######################################################################
# Copy data/ directory target into bin/data/

file(GLOB_RECURSE src_data_files
  RELATIVE ${SOURCE_DATA_DIR}/ "${SOURCE_DATA_DIR}/*.*")
foreach(fn ${src_data_files})
  add_custom_command(
    OUTPUT ${DATA_OUTPUT_DIR}/${fn}
    COMMAND ${CMAKE_COMMAND} -E copy ${SOURCE_DATA_DIR}/${fn} ${DATA_OUTPUT_DIR}/${fn}
    MAIN_DEPENDENCY ${SOURCE_DATA_DIR}/${fn})
  list(APPEND out_data_files ${DATA_OUTPUT_DIR}/${fn})
endforeach()

if(ENABLE_I18N_STRINGS AND GIT_FOUND)
  # Copy original en.ini to strings.git/en.ini to keep it updated. We
  # have to manually sync the "en.ini" file in the "strings" repo from
  # the "aseprite" repo.
  add_custom_command(
    OUTPUT ${DATA_OUTPUT_DIR}/strings.git/en.ini
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SOURCE_DATA_DIR}/strings/en.ini ${DATA_OUTPUT_DIR}/strings.git/en.ini
    MAIN_DEPENDENCY ${SOURCE_DATA_DIR}/strings/en.ini)
  list(APPEND out_data_files ${DATA_OUTPUT_DIR}/strings.git/en.ini)
endif()

add_custom_command(
  OUTPUT ${DATA_OUTPUT_DIR}/README.md
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/../README.md ${DATA_OUTPUT_DIR}/README.md
  MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/../README.md)
list(APPEND out_data_files ${DATA_OUTPUT_DIR}/README.md)

add_custom_command(
  OUTPUT ${DATA_OUTPUT_DIR}/AUTHORS.md
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/../AUTHORS.md ${DATA_OUTPUT_DIR}/AUTHORS.md
  MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/../AUTHORS.md)
list(APPEND out_data_files ${DATA_OUTPUT_DIR}/AUTHORS.md)

add_custom_command(
  OUTPUT ${DATA_OUTPUT_DIR}/EULA.txt
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/../EULA.txt ${DATA_OUTPUT_DIR}/EULA.txt
  MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/../EULA.txt)
list(APPEND out_data_files ${DATA_OUTPUT_DIR}/EULA.txt)

add_custom_command(
  OUTPUT ${DATA_OUTPUT_DIR}/docs/LICENSES.md
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/../docs/LICENSES.md ${DATA_OUTPUT_DIR}/docs/LICENSES.md
  MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/../docs/LICENSES.md)
list(APPEND out_data_files ${DATA_OUTPUT_DIR}/docs/LICENSES.md)

add_custom_target(copy_data DEPENDS clone_strings ${out_data_files})

######################################################################
# Aseprite application

if(ENABLE_ASEPRITE_EXE)
  if(WIN32)
    set(main_resources
      main/win/resources_win32.rc
      main/win/settings.manifest)
  endif()

  set(BUNDLE_PARAM "")
  set(INSTALL_OPT RUNTIME)
  if(APPLE)
    set(BUNDLE_PARAM MACOSX_BUNDLE)
    set(INSTALL_OPT BUNDLE)
  endif()

  add_executable(aseprite ${BUNDLE_PARAM}
    main/main.cpp
    ${main_resources})
  if(LAF_BACKEND STREQUAL "skia")
    if(WIN32)
      set_target_properties(aseprite PROPERTIES WIN32_EXECUTABLE true)
    endif()
  endif()
  set_target_properties(aseprite PROPERTIES LINK_FLAGS "${LAF_BACKEND_LINK_FLAGS}")
  if(APPLE)
    set_target_properties(aseprite PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_LIST_DIR}/main/osx/Info.plist")

    # As the output now is inside the Aseprite.app bundle, we generate
    # a symlink to replace the old bin/aseprite binary and run the
    # binary inside the .app bundle.
    add_custom_command(
      TARGET aseprite POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E create_symlink "${CMAKE_BINARY_DIR}/bin/Aseprite.app/Contents/MacOS/aseprite" "${CMAKE_BINARY_DIR}/bin/aseprite")

    # Create a bin/data link to bin/Aseprite.app/Contents/Resources/data
    # so tests can load the data too (as tests aren't linked inside the
    # app bundle)
    if(IS_DIRECTORY "${ORIGINAL_DATA_OUTPUT_DIR}" AND
       NOT IS_SYMLINK "${ORIGINAL_DATA_OUTPUT_DIR}")
      file(RENAME "${ORIGINAL_DATA_OUTPUT_DIR}" "${ORIGINAL_DATA_OUTPUT_DIR}-deprecated")
    endif()
    file(MAKE_DIRECTORY "${DATA_OUTPUT_DIR}")
    file(CREATE_LINK "${DATA_OUTPUT_DIR}" "${ORIGINAL_DATA_OUTPUT_DIR}" SYMBOLIC)
  endif()
  target_link_libraries(aseprite app-lib)
  add_dependencies(aseprite copy_data)

  if(LAF_BACKEND_LINK_FLAGS)
    set_target_properties(aseprite PROPERTIES LINK_FLAGS
      ${LAF_BACKEND_LINK_FLAGS})
  endif()

  install(TARGETS aseprite
    ${INSTALL_OPT} DESTINATION bin)

  install(DIRECTORY ../data
    DESTINATION share/aseprite)
endif()

######################################################################
# Tests

if(ENABLE_TESTS)
  include(FindTests)
  find_tests(doc doc-lib)
  find_tests(doc/algorithm doc-lib)
  find_tests(view view-lib)
  find_tests(render render-lib)
  find_tests(ui ui-lib)
  find_tests(app/cli app-lib)
  find_tests(app/file app-lib)
  find_tests(app/ui app-lib)
  find_tests(app app-lib)
  find_tests(. app-lib)

  # Add the /tests/run-tests.sh script as a CMake Test
  if (ENABLE_SCRIPTING)
    find_package(Msys)
    find_package(Cygwin)
    find_program(SHELL_EXECUTABLE
            NAMES bash sh
            PATHS
            "$ENV{ProgramFiles}/Git/bin"
            "${MSYS_INSTALL_PATH}/usr/bin"
            "${CYGWIN_INSTALL_PATH}/bin"
            NO_DEFAULT_PATH
    )
    if(NOT SHELL_EXECUTABLE)
      find_program(SHELL_EXECUTABLE NAMES bash zsh sh REQUIRED)
    endif()

    add_test(
            NAME integration_tests
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../tests/
            COMMAND "${SHELL_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tests/run-tests.sh"
    )
    set_tests_properties(integration_tests PROPERTIES ENVIRONMENT "ASEPRITE=$<TARGET_FILE:aseprite>;PATH=$ENV{PATH}")
  endif()
endif()

if(ENABLE_BENCHMARKS)
  include(FindBenchmarks)
  find_benchmarks(app app-lib)
  find_benchmarks(doc doc-lib)
  find_benchmarks(doc/algorithm doc-lib)
  find_benchmarks(render render-lib)
  find_benchmarks(ui ui-lib)
endif()
