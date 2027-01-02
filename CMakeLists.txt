cmake_minimum_required(VERSION 3.20)
project(nwd_reader VERSION 0.96.0 LANGUAGES C CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)
option(NWD_BUILD_EXAMPLES "Build standalone reader examples" OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON) # zlib is installed through the nwd export below.
add_subdirectory(third_party/zlib-1.3.1 EXCLUDE_FROM_ALL)
set_target_properties(zlibstatic PROPERTIES EXPORT_NAME zlib
  INTERFACE_INCLUDE_DIRECTORIES "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib-1.3.1>;$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib-1.3.1>;$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
add_library(nwd_sqlite STATIC third_party/sqlite/sqlite3.c)
set_target_properties(nwd_sqlite PROPERTIES EXPORT_NAME sqlite)
target_compile_definitions(nwd_sqlite PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_TEMP_STORE=3 SQLITE_DQS=0)
target_link_libraries(nwd_sqlite PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
add_library(nwd_bzip2 STATIC
  third_party/bzip2-1.0.8/blocksort.c
  third_party/bzip2-1.0.8/huffman.c
  third_party/bzip2-1.0.8/crctable.c
  third_party/bzip2-1.0.8/randtable.c
  third_party/bzip2-1.0.8/compress.c
  third_party/bzip2-1.0.8/decompress.c
  third_party/bzip2-1.0.8/bzlib.c)
set_target_properties(nwd_bzip2 PROPERTIES EXPORT_NAME bzip2)
target_include_directories(nwd_bzip2 PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/bzip2-1.0.8>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
include(cmake/NwdExpat.cmake)
add_library(nwd_reader STATIC src/container.cpp src/geometry.cpp src/primitives.cpp src/text.cpp src/billboard.cpp src/fragment_view.cpp src/plot.cpp src/attributes.cpp src/scene.cpp src/metadata.cpp src/viewpoints.cpp src/access.cpp src/partition_fields.cpp src/nwf.cpp src/project.cpp src/affine_factor.cpp src/view_transforms.cpp src/surface_frame.cpp src/clip_box.cpp src/clip_state.cpp src/clip_planes.cpp src/clip_loading.cpp src/assets.cpp src/asset_graph.cpp src/asset_values.cpp src/schema.cpp src/products.cpp src/clash.cpp src/annotations.cpp src/animation.cpp src/blowfish.cpp src/database.cpp src/lightworks.cpp src/presenter.cpp src/presenter_materials.cpp src/lwi.cpp src/selection.cpp src/property_index.cpp src/search_values.cpp src/saved_paths.cpp src/node_guids.cpp src/rcs.cpp src/rcp.cpp src/dwfx.cpp src/dwfx_text.cpp src/studio_normals.cpp third_party/tiny-aes/aes.c)
set_source_files_properties(third_party/tiny-aes/aes.c PROPERTIES COMPILE_DEFINITIONS "CBC=0;CTR=0;AES_init_ctx=nwd_lwa_aes_init;AES_ECB_decrypt=nwd_lwa_aes_decrypt;AES_ECB_encrypt=nwd_lwa_aes_encrypt")
add_library(nwd::reader ALIAS nwd_reader)
target_sources(nwd_reader PRIVATE src/import_report.cpp)
target_sources(nwd_reader PRIVATE src/name_resources.cpp src/search_query.cpp src/search_paths.cpp src/node_overrides.cpp)
target_sources(nwd_reader PRIVATE src/fbx.cpp src/fbx_decoder.c src/rfa.cpp src/native_paths.cpp src/rcp_geometry.cpp src/rcp_regions.cpp src/rcp_views.cpp src/rcp_classifications.cpp src/rcp_annotations.cpp src/rcp_attachments.cpp src/rcp_registration.cpp src/rcp_resources.cpp src/rcp_navigation.cpp)
install(FILES third_party/ufbx/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses RENAME ufbx.txt)
target_sources(nwd_reader PRIVATE src/ies.cpp src/path_dictionary.cpp src/grid.cpp src/grid_project.cpp src/redline.cpp src/spatial.cpp src/tagged_transform.cpp)
target_sources(nwd_reader PRIVATE src/inline_partition.cpp src/inline_model.cpp src/protein_schema.cpp
    src/model_base_action.cpp src/transform_evaluation.cpp)
set_target_properties(nwd_reader PROPERTIES EXPORT_NAME reader)
target_compile_features(nwd_reader PUBLIC cxx_std_20)
target_include_directories(nwd_reader PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}> PRIVATE src third_party)
target_link_libraries(nwd_reader PRIVATE zlibstatic nwd_bzip2 nwd_sqlite nwd_expat Threads::Threads)
if(MSVC)
 target_compile_options(nwd_reader PRIVATE /W4 /permissive- /utf-8)
else()
 target_compile_options(nwd_reader PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(NWD_BUILD_EXAMPLES)
  add_executable(nwd_project_example examples/project.cpp)
  target_link_libraries(nwd_project_example PRIVATE nwd::reader)
  if(MINGW)
    target_link_options(nwd_project_example PRIVATE -municode)
  endif()
  add_executable(nwd_rcs_reader_example examples/rcs_reader.cpp)
  target_link_libraries(nwd_rcs_reader_example PRIVATE nwd::reader)
  add_executable(nwd_rcp_example examples/rcp.cpp)
  target_link_libraries(nwd_rcp_example PRIVATE nwd::reader)
  if(MINGW)
    target_link_options(nwd_rcs_reader_example PRIVATE -municode)
    target_link_options(nwd_rcp_example PRIVATE -municode)
  endif()
endif()
install(TARGETS nwd_reader zlibstatic nwd_bzip2 nwd_sqlite nwd_expat EXPORT nwdTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES LICENSE NOTICE THIRD_PARTY_NOTICES.md DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd)
install(FILES third_party/zlib-1.3.1/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses RENAME zlib.txt)
install(FILES third_party/bzip2-1.0.8/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses RENAME bzip2.txt)
install(FILES third_party/json-LICENSE.MIT DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses)
install(FILES third_party/blowfish-LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses)
install(EXPORT nwdTargets NAMESPACE nwd:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nwd)
configure_package_config_file(cmake/nwdConfig.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/nwdConfig.cmake INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nwd)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/nwdConfigVersion.cmake VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/nwdConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/nwdConfigVersion.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nwd)

install(FILES third_party/sqlite/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses RENAME sqlite.txt)

install(FILES third_party/tiny-aes/unlicense.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses RENAME tiny-aes.txt)

install(FILES third_party/expat/COPYING DESTINATION ${CMAKE_INSTALL_DATADIR}/nwd/licenses RENAME expat.txt)
