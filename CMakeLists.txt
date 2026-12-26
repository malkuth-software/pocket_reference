# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Pocket Reference: GUI.Forms' API reference as a program. Its pages are
# generated from a GUI.Forms checkout's docs (POCKET_REFERENCE_DOCS), each
# control page's figure is that control's stock specimen rendered through
# the SDK, and the whole is coded into reference.pack with the coder in
# pack_coder/ (copied from Pocket Library).
cmake_minimum_required(VERSION 3.25)
project(PocketReference VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# GUI.Forms, as Plan Paint takes it: the pinned source
# (third_party/gui-forms.lock.json, scripts/fetch-gui-forms.py) built in
# this tree, or an installed SDK found on CMAKE_PREFIX_PATH.
set(POCKET_REFERENCE_TOOLKIT_SOURCE_DIR "" CACHE PATH "Pinned GUI.Forms source, built in this tree")
# Pocket Reference's content for a program that has GUI.Forms already and
# shows the reference inside a window of its own (the malkuthsoft.com
# site's card): the library pocket_reference_content on the host's toolkit,
# with no executable, tool, test or pack. The host makes the frame and the
# browser itself (src/reference_browser.hpp, WindowUse::hosted) and compiles
# the theme package on the windows-professional base.
option(POCKET_REFERENCE_CONTENT "Only the reference's libraries, for a program that hosts it" OFF)
if(POCKET_REFERENCE_CONTENT)
  if(NOT TARGET GUIForms::Application)
    message(FATAL_ERROR "POCKET_REFERENCE_CONTENT: add Pocket Reference after the host's GUI.Forms")
  endif()
  set(pocket_reference_default_docs "")
elseif(POCKET_REFERENCE_TOOLKIT_SOURCE_DIR)
  set(GUI_FORMS_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
  set(GUI_FORMS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(GUI_FORMS_ENABLE_HARFBUZZ_TEXT ON CACHE BOOL "" FORCE)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(GUI_FORMS_ENABLE_LINUX_HOST ON CACHE BOOL "" FORCE)
  endif()
  add_subdirectory("${POCKET_REFERENCE_TOOLKIT_SOURCE_DIR}" toolkit EXCLUDE_FROM_ALL)
  set(GUIForms_FONT_DIR "${POCKET_REFERENCE_TOOLKIT_SOURCE_DIR}/assets/fonts")
  # The toolkit's add_subdirectory scope keeps the theme embed script's
  # directory to itself, so name it here as well.
  set(GUI_FORMS_THEME_EMBED_SCRIPT "${POCKET_REFERENCE_TOOLKIT_SOURCE_DIR}/cmake/GUIFormsThemeEmbed.cmake")
  set(pocket_reference_default_docs "${POCKET_REFERENCE_TOOLKIT_SOURCE_DIR}")
else()
  # Keep the selected SDK ahead of ambient headers from another SDK.
  set(CMAKE_NO_SYSTEM_FROM_IMPORTED ON)
  find_package(GUIForms 1.0 CONFIG REQUIRED COMPONENTS Application)
  set_property(TARGET GUIForms::Application PROPERTY IMPORTED_NO_SYSTEM TRUE)
  set(pocket_reference_default_docs "")
endif()
if(NOT TARGET stxlib::algorithms)
  find_package(stxlib CONFIG REQUIRED)
endif()
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# stx_map, the map page's decoder and built-in world map: a local stx
# checkout (POCKET_REFERENCE_STX_SOURCE_DIR), an installed package, or the
# pinned commit (third_party/stx-map.lock.json) fetched at configure time.
# It has no dependencies.
set(POCKET_REFERENCE_STX_SOURCE_DIR "" CACHE PATH "A local stx checkout to take stx_map from")
if(NOT TARGET stx_map::stx_map)
  if(POCKET_REFERENCE_STX_SOURCE_DIR)
    add_subdirectory("${POCKET_REFERENCE_STX_SOURCE_DIR}/stx_map" stx_map EXCLUDE_FROM_ALL)
  else()
    find_package(stx_map 1.0 CONFIG QUIET)
    if(NOT stx_map_FOUND)
      file(READ "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stx-map.lock.json" pocket_reference_stx_lock)
      string(JSON pocket_reference_stx_repository GET "${pocket_reference_stx_lock}" repository)
      string(JSON pocket_reference_stx_commit GET "${pocket_reference_stx_lock}" commit)
      string(JSON pocket_reference_stx_subdirectory GET "${pocket_reference_stx_lock}" subdirectory)
      include(FetchContent)
      FetchContent_Declare(pocket_reference_stx
        GIT_REPOSITORY "https://github.com/${pocket_reference_stx_repository}.git"
        GIT_TAG "${pocket_reference_stx_commit}"
        SOURCE_SUBDIR "${pocket_reference_stx_subdirectory}")
      FetchContent_MakeAvailable(pocket_reference_stx)
    endif()
  endif()
endif()

set(POCKET_REFERENCE_DOCS "${pocket_reference_default_docs}" CACHE PATH
    "The GUI.Forms checkout whose docs/api the pack is made from (the toolkit source by default)")

add_library(pocket_reference_coder STATIC pack_coder/lz_coder.cpp pack_coder/sha256.cpp)
target_compile_features(pocket_reference_coder PUBLIC cxx_std_20)

# The map page (src/map/): the model, the tiles and the two controls, as a
# library the program and the map tests link.
add_library(pocket_reference_map STATIC src/map/capitals.cpp src/map/world_map.cpp src/map/map_tiles.cpp
            src/map/clusters.cpp src/map/fan_geometry.cpp src/map/map_camera.cpp src/map/fan_out.cpp
            src/map/map_view.cpp)
target_compile_features(pocket_reference_map PUBLIC cxx_std_20)
target_include_directories(pocket_reference_map PUBLIC src)
target_link_libraries(pocket_reference_map PUBLIC GUIForms::Application stx_map::stx_map)

# The reference: the book, the page, the browser and the forms it shows
# (the frame, which the program's window holds, and the panes the browser
# puts in its split). The page pane names the application's own control,
# ReferencePage; the map pane names MapView.
add_library(pocket_reference_content STATIC src/reference_document.cpp src/reference_page.cpp
            src/reference_browser.cpp src/reference_controls.cpp)
target_compile_features(pocket_reference_content PUBLIC cxx_std_20)
target_include_directories(pocket_reference_content PUBLIC src)
target_link_libraries(pocket_reference_content PUBLIC GUIForms::Application stxlib::algorithms
                      pocket_reference_coder pocket_reference_map)
gui_forms_add_form(pocket_reference_content forms/reference_frame.form CLASS ReferenceFrame
                   NAMESPACE pocket_reference DERIVED)
gui_forms_add_form(pocket_reference_content forms/contents_pane.form CLASS ContentsPane
                   NAMESPACE pocket_reference DERIVED)
gui_forms_add_form(pocket_reference_content forms/page_pane.form CLASS PagePane NAMESPACE pocket_reference
                   DERIVED TYPES "reference_page,pocket_reference::ReferencePage,scrollable_control,reference_page.hpp")
gui_forms_add_form(pocket_reference_content forms/map_pane.form CLASS MapPane NAMESPACE pocket_reference
                   DERIVED TYPES "map_view,pocket_reference::map::MapView,panel,map/map_view.hpp")
# The generated headers are part of the library's interface (the browser's
# header includes them).
target_include_directories(pocket_reference_content PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/gui_forms_forms")
if(POCKET_REFERENCE_CONTENT)
  return()
endif()

add_executable(pocket-reference-pack tools/pack_main.cpp)
target_link_libraries(pocket-reference-pack PRIVATE pocket_reference_coder)

# Renders the stock specimen of each control a page shows a figure of.
add_executable(pocket-reference-figures tools/figures_main.cpp)
target_link_libraries(pocket-reference-figures PRIVATE GUIForms::Application)

set(pocket_reference_sources src/main.cpp)
if(APPLE)
  add_executable(pocket-reference MACOSX_BUNDLE ${pocket_reference_sources})
  set_target_properties(pocket-reference PROPERTIES
    BUILD_RPATH "@executable_path/../Frameworks"
    INSTALL_RPATH "@executable_path/../Frameworks"
    BUILD_WITH_INSTALL_RPATH TRUE)
else()
  add_executable(pocket-reference WIN32 ${pocket_reference_sources})
  # x86_64-pc-windows-msvc: a WIN32 program that defines main enters at
  # mainCRTStartup (the startup's WinMainCRTStartup calls WinMain).
  if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    target_link_options(pocket-reference PRIVATE "LINKER:/ENTRY:mainCRTStartup")
  endif()
endif()
set_target_properties(pocket-reference PROPERTIES OUTPUT_NAME PocketReference)
# Pocket Reference's identity (GUI.Forms application identity) from the one
# icon file: on Windows the ICON, VERSIONINFO and manifest resources, on
# macOS the .icns and the Info.plist keys, on Linux the .desktop file and
# icon sizes, and the icon every window shows. Registers
# pocket-reference_application_identity.
gui_forms_application_identity(pocket-reference
  NAME "Pocket Reference" ID com.malkuthsoft.pocketreference VERSION ${PROJECT_VERSION}
  VENDOR "Malkuth Software" ICON assets/app-icon.svg
  DESCRIPTION "GUI.Forms API reference" CATEGORIES "Development;Documentation;")
target_link_libraries(pocket-reference PRIVATE pocket_reference_content)
# All the program's C++ allocations come from STXlib's allocator, as in
# GUI.Forms' own programs; a sanitizer build keeps the toolchain's operator new.
gui_forms_use_library_allocator(pocket-reference)

# The program's window: the frame (pocket_reference_content's form), filling it.
gui_forms_add_form(pocket-reference forms/reference_window.form CLASS ReferenceWindow NAMESPACE pocket_reference
                   DERIVED TYPES "reference_frame,pocket_reference::ReferenceFrame,panel,reference_frame_form.hpp")
target_include_directories(pocket-reference PRIVATE src)
gui_forms_add_theme(pocket-reference themes/pocket_reference FUNCTION pocket_reference_theme
                    NAMESPACE pocket_reference
                    FORMS forms/reference_window.form forms/reference_frame.form forms/contents_pane.form
                          forms/page_pane.form forms/map_pane.form)

# The map page's tests (tests/): the model without a window, and the view
# in a window off screen.
option(POCKET_REFERENCE_TESTS "Build the map page's tests" ON)
if(POCKET_REFERENCE_TESTS)
  enable_testing()
  add_executable(pocket-reference-map-model-tests tests/map_model_tests.cpp)
  target_link_libraries(pocket-reference-map-model-tests PRIVATE pocket_reference_map)
  gui_forms_use_library_allocator(pocket-reference-map-model-tests)
  add_test(NAME pocket_reference_map_model COMMAND pocket-reference-map-model-tests)
  add_executable(pocket-reference-map-view-tests tests/map_view_tests.cpp)
  target_link_libraries(pocket-reference-map-view-tests PRIVATE pocket_reference_map)
  gui_forms_use_library_allocator(pocket-reference-map-view-tests)
  add_test(NAME pocket_reference_map_view COMMAND pocket-reference-map-view-tests)
  # The control declarations a program baking the theme package reads
  # (themes/pocket_reference/controls.decl) are the program's own types as
  # they are now: written again and compared, where the program runs.
  if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME pocket_reference_declarations
             COMMAND ${CMAKE_COMMAND} "-DPROGRAM=$<TARGET_FILE:pocket-reference>"
                     "-DEXPECTED=${CMAKE_CURRENT_SOURCE_DIR}/themes/pocket_reference/controls.decl"
                     "-DWRITTEN=${CMAKE_CURRENT_BINARY_DIR}/controls.decl"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/compare_declarations.cmake")
  endif()
endif()

# The pack: the page text from the docs, the figures it names, then the
# coded pack, copied into the bundle's Resources (beside the program
# elsewhere).
if(POCKET_REFERENCE_DOCS)
  set(pocket_reference_text "${CMAKE_CURRENT_BINARY_DIR}/reference.txt")
  set(pocket_reference_figures "${CMAKE_CURRENT_BINARY_DIR}/figures")
  set(pocket_reference_figures_list "${pocket_reference_figures}/figures.txt")
  set(pocket_reference_pack "${CMAKE_CURRENT_BINARY_DIR}/reference.pack")
  file(GLOB pocket_reference_rst CONFIGURE_DEPENDS "${POCKET_REFERENCE_DOCS}/docs/api/*.rst"
       "${POCKET_REFERENCE_DOCS}/docs/api/generated/*.rst")
  add_custom_command(OUTPUT "${pocket_reference_text}"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_reference_text.py"
            --gui-forms "${POCKET_REFERENCE_DOCS}" --out "${pocket_reference_text}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_reference_text.py" ${pocket_reference_rst}
            "${POCKET_REFERENCE_DOCS}/manifests/controls.json"
    COMMENT "Pocket Reference: writing the page text"
    VERBATIM)
  add_custom_command(OUTPUT "${pocket_reference_figures_list}"
    COMMAND pocket-reference-figures "${pocket_reference_text}" "${pocket_reference_figures}"
    DEPENDS pocket-reference-figures "${pocket_reference_text}"
    COMMENT "Pocket Reference: rendering the figures"
    VERBATIM)
  add_custom_command(OUTPUT "${pocket_reference_pack}"
    COMMAND pocket-reference-pack "${pocket_reference_text}" "${pocket_reference_figures_list}"
            "${pocket_reference_pack}"
    DEPENDS pocket-reference-pack "${pocket_reference_text}" "${pocket_reference_figures_list}"
    COMMENT "Pocket Reference: coding the pack"
    VERBATIM)
  add_custom_target(pocket-reference-pack-file DEPENDS "${pocket_reference_pack}")
  add_dependencies(pocket-reference pocket-reference-pack-file)
  if(APPLE)
    set(pocket_reference_pack_destination "$<TARGET_BUNDLE_CONTENT_DIR:pocket-reference>/Resources")
  else()
    set(pocket_reference_pack_destination "$<TARGET_FILE_DIR:pocket-reference>")
  endif()
  add_custom_command(TARGET pocket-reference POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${pocket_reference_pack_destination}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${pocket_reference_pack}" "${pocket_reference_pack_destination}/reference.pack"
    VERBATIM)
endif()
