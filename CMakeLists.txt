cmake_minimum_required(VERSION 3.23)
project(DragonEyes VERSION 0.1.0 LANGUAGES C CXX)

option(DRAGON_EYES_BUILD_TESTS "Compile les tests" ON)
option(DRAGON_EYES_BUILD_EXAMPLES "Compile le plugin d'exemple" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

find_package(LibClang 0.64 REQUIRED)
find_package(Threads REQUIRED)
include(TreeSitter)
include(Languages)

add_library(dragon_eyes_options INTERFACE)
if(MSVC)
  target_compile_options(dragon_eyes_options INTERFACE /W4 /permissive- /utf-8 /EHsc)
  target_compile_definitions(dragon_eyes_options INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(dragon_eyes_options INTERFACE -Wall -Wextra)
endif()

# En-têtes publics : tout ce dont un plugin a besoin.
add_library(dragon_eyes_api INTERFACE)
target_include_directories(dragon_eyes_api INTERFACE include)
target_compile_features(dragon_eyes_api INTERFACE cxx_std_20)

set(report_source "${CMAKE_CURRENT_BINARY_DIR}/report_template.cpp")
add_custom_command(
  OUTPUT "${report_source}"
  COMMAND ${CMAKE_COMMAND} "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/resources/report.html"
          "-DOUTPUT=${report_source}" -DNAME=kReportTemplate -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake"
  DEPENDS resources/report.html cmake/EmbedFile.cmake
  VERBATIM)

# Analyse dynamique : mesure propre à chaque système, et agent chargé dans le programme mesuré.
set(has_agent OFF)
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND MSVC)
  set(profile_sources src/profile/capture_windows.cpp)
  set(profile_libraries dbghelp winmm)
  set(has_agent ON)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(profile_sources src/profile/capture_linux.cpp)
  set(has_agent ON)
else()
  set(profile_sources src/profile/capture_unsupported.cpp)
endif()

add_library(
  dragon_eyes_core STATIC
  src/analysis/compiler_rules.cpp
  src/analysis/concurrency_rules.cpp
  src/analysis/dead_code.cpp
  src/analysis/duplication.cpp
  src/analysis/engine.cpp
  src/analysis/component_rules.cpp
  src/analysis/fact_rules.cpp
  src/analysis/include_rules.cpp
src/analysis/loop_rules.cpp
  src/analysis/practice_rules.cpp
  src/analysis/profile_rules.cpp
  src/analysis/account_rules.cpp
  src/analysis/queries.cpp
src/analysis/query_rules.cpp
  src/analysis/schema_rules.cpp
src/analysis/sql_source.cpp
  src/analysis/secrets.cpp
  src/analysis/standards.cpp
  src/analysis/structure_rules.cpp
  src/analysis/taint_flow.cpp
  src/analysis/unused_fields.cpp
  src/cli/cli.cpp
  src/cli/options.cpp
  src/generic/checks.cpp
  src/generic/generic_parser.cpp
  src/generic/language.cpp
  src/generic/reader.cpp
  src/graph/graph.cpp
  src/parser/body_analyzer.cpp
  src/parser/call_analyzer.cpp
  src/parser/clang_support.cpp
  src/parser/clang_tools.cpp
  src/parser/concurrency_tracker.cpp
  src/parser/expressions.cpp
  src/parser/growth_tracker.cpp
  src/parser/include_usage.cpp
  src/parser/move_tracker.cpp
  src/parser/parser.cpp
  src/parser/taint_catalog.cpp
  src/parser/taint_tracker.cpp
  src/parser/tu_visitor.cpp
  src/parser/usage.cpp
  src/parser/value_tracker.cpp
  src/plugin/plugin_loader.cpp
  src/profile/builder.cpp
  src/profile/function_locator.cpp
  src/profile/sanitizer.cpp
  src/profile/sanitizer_log.cpp
  src/profile/tables.cpp
  ${profile_sources}
  src/project/changes.cpp
  src/project/config.cpp
  src/project/history.cpp
  src/project/loader.cpp
  src/project/msbuild.cpp
  src/project/packages.cpp
  src/project/schema.cpp
  src/project/xml.cpp
  src/report/baseline.cpp
  src/report/exporters.cpp
  src/report/profile_report.cpp
  src/report/sanitizer_report.cpp
  src/report/serialization.cpp
  src/util/files.cpp
  src/util/lexer.cpp
  src/util/process.cpp
  src/util/secret_names.cpp
  src/util/sql.cpp
  src/web/api_check.cpp
  src/web/api_reader.cpp
  src/web/api_routes.cpp
  src/web/api_table.cpp
  src/web/api_values.cpp
  src/web/fixed.cpp
  src/web/flow.cpp
  src/web/module.cpp
  src/web/mutation.cpp
  src/web/react.cpp
  src/web/route_check.cpp
  src/web/routes.cpp
  src/web/security.cpp
  src/web/sequential.cpp
  src/web/subscriptions.cpp
  src/web/swallowed.cpp
  src/web/syntax.cpp
  src/web/web_lexer.cpp
  src/web/web_parser.cpp
  "${report_source}"
  ${sheet_sources})
target_include_directories(dragon_eyes_core PUBLIC src)
target_include_directories(dragon_eyes_core SYSTEM PUBLIC third_party)
target_compile_definitions(
  dragon_eyes_core
  PUBLIC DRAGON_EYES_VERSION="${PROJECT_VERSION}"
  PRIVATE $<$<BOOL:${LibClang_RESOURCE_DIR}>:DRAGON_EYES_CLANG_RESOURCE_DIR="${LibClang_RESOURCE_DIR}">
          $<$<BOOL:${LibClang_EXECUTABLE}>:DRAGON_EYES_CLANG_EXECUTABLE="${LibClang_EXECUTABLE}">)
target_link_libraries(
  dragon_eyes_core
  PUBLIC dragon_eyes_api
  PRIVATE dragon_eyes_options dragon_eyes_grammars LibClang::LibClang Threads::Threads
          ${CMAKE_DL_LIBS}
          $<$<PLATFORM_ID:Windows>:shell32> ${profile_libraries})

if(has_agent)
  if(WIN32)
    add_library(dragon_eyes_agent SHARED src/profile/agent/agent_windows.cpp)
    # Le programme mesuré n'a pas forcément le même moteur C : l'agent embarque le sien.
    set_property(TARGET dragon_eyes_agent
                 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  else()
    add_library(dragon_eyes_agent SHARED src/profile/agent/agent_linux.cpp)
    target_compile_options(dragon_eyes_agent PRIVATE -fno-exceptions -fno-rtti)
    target_link_libraries(dragon_eyes_agent PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  endif()
  target_include_directories(dragon_eyes_agent PRIVATE src)
  target_link_libraries(dragon_eyes_agent PRIVATE dragon_eyes_options)
  set_target_properties(dragon_eyes_agent PROPERTIES LIBRARY_OUTPUT_DIRECTORY
                                                     "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
endif()

add_executable(dragon-eyes src/main.cpp)
target_link_libraries(dragon-eyes PRIVATE dragon_eyes_core dragon_eyes_options)
if(has_agent)
  add_dependencies(dragon-eyes dragon_eyes_agent)
endif()
if(MSVC)
  target_sources(dragon-eyes PRIVATE resources/dragon-eyes.manifest)
endif()
if(WIN32)
  add_custom_command(
    TARGET dragon-eyes POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:LibClang::LibClang>
            $<TARGET_FILE_DIR:dragon-eyes>
    VERBATIM)
endif()

if(DRAGON_EYES_BUILD_EXAMPLES)
  add_subdirectory(plugins/example)
endif()
if(DRAGON_EYES_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# Distribution autonome : exécutable, libclang, en-têtes internes de clang et API des plugins.
include(GNUInstallDirs)
install(TARGETS dragon-eyes RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(has_agent)
  # À côté de l'exécutable, où celui-ci le cherche.
  install(TARGETS dragon_eyes_agent RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
                                    LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(DIRECTORY include/dragon_eyes DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(WIN32)
  install(FILES $<TARGET_FILE:LibClang::LibClang> DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(LibClang_RESOURCE_DIR)
  install(DIRECTORY "${LibClang_RESOURCE_DIR}/include"
          DESTINATION ${CMAKE_INSTALL_BINDIR}/clang-resource)
endif()
install(FILES "${tree_sitter_SOURCE_DIR}/LICENSE" RENAME tree-sitter.txt
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/dragon-eyes)
foreach(grammar javascript typescript)
  install(FILES "${tree_sitter_${grammar}_SOURCE_DIR}/LICENSE" RENAME tree-sitter-${grammar}.txt
          DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/dragon-eyes)
endforeach()
set(CPACK_PACKAGE_VENDOR "Dragon-Eyes")
if(WIN32)
  set(CPACK_GENERATOR ZIP)
else()
  set(CPACK_GENERATOR TGZ)
endif()
include(CPack)
