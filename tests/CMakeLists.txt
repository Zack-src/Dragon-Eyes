add_executable(dragon_eyes_tests main.cpp test_analysis.cpp test_crossfile.cpp test_graph.cpp test_practices.cpp test_profile.cpp test_project.cpp
                                 test_report.cpp test_sanitizer.cpp test_util.cpp test_web.cpp test_generic.cpp test_languages.cpp test_accounts.cpp test_schema.cpp test_changes.cpp)
                                 test_report.cpp test_sanitizer.cpp test_util.cpp test_web.cpp test_generic.cpp test_languages.cpp test_accounts.cpp test_schema.cpp test_queries.cpp)
target_link_libraries(dragon_eyes_tests PRIVATE dragon_eyes_core dragon_eyes_options)
target_compile_definitions(dragon_eyes_tests
                           PRIVATE FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
                                   PROFILED_SOURCES="${CMAKE_CURRENT_SOURCE_DIR}/profiled"
                                   PROFILED_PROGRAM="$<TARGET_FILE:dragon_eyes_profiled>")

# Programme mesuré par les tests : sans optimisation, pour que chaque fonction soit visible.
add_executable(dragon_eyes_profiled profiled/target.cpp)
target_link_libraries(dragon_eyes_profiled PRIVATE Threads::Threads)
if(MSVC)
  target_compile_options(dragon_eyes_profiled PRIVATE /EHsc /utf-8 /Od /Ob0 /Zi)
  target_link_options(dragon_eyes_profiled PRIVATE /DEBUG)
else()
  target_compile_options(dragon_eyes_profiled PRIVATE -O0 -g)
endif()
add_dependencies(dragon_eyes_tests dragon_eyes_profiled)
if(MSVC)
  target_sources(dragon_eyes_tests PRIVATE ../resources/dragon-eyes.manifest)
endif()
# libclang.dll est copiée à côté des exécutables par la cible dragon-eyes.
add_dependencies(dragon_eyes_tests dragon-eyes)
add_test(NAME unit COMMAND dragon_eyes_tests)

# Programme fautif, pour `dragon-eyes sanitize`. Tous les compilateurs n'ont pas de sanitizer.
include(CheckCXXSourceCompiles)
function(add_sanitized name definition)
  add_executable(${name} sanitized/target.cpp)
  target_link_libraries(${name} PRIVATE Threads::Threads)
  target_compile_options(${name} PRIVATE ${ARGN})
  add_dependencies(dragon_eyes_tests ${name})
  target_compile_definitions(dragon_eyes_tests PRIVATE ${definition}="$<TARGET_FILE:${name}>")
endfunction()
if(MSVC)
  get_filename_component(compiler_folder "${CMAKE_CXX_COMPILER}" DIRECTORY)
  set(asan_library "${compiler_folder}/clang_rt.asan_dynamic-x86_64.dll")
  if(EXISTS "${asan_library}" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_sanitized(dragon_eyes_sanitized SANITIZED_PROGRAM /EHsc /utf-8 /Od /Zi /fsanitize=address)
    target_link_options(dragon_eyes_sanitized PRIVATE /DEBUG /INCREMENTAL:NO)
    add_custom_command(
      TARGET dragon_eyes_sanitized POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${asan_library}"
              $<TARGET_FILE_DIR:dragon_eyes_sanitized>
      VERBATIM)
  endif()
else()
  set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=address,undefined)
  check_cxx_source_compiles("int main() { return 0; }" has_address_sanitizer)
  set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=thread)
  check_cxx_source_compiles("int main() { return 0; }" has_thread_sanitizer)
  unset(CMAKE_REQUIRED_LINK_OPTIONS)
  if(has_address_sanitizer AND has_thread_sanitizer)
    add_sanitized(dragon_eyes_sanitized SANITIZED_PROGRAM -O0 -g -fsanitize=address,undefined)
    target_link_options(dragon_eyes_sanitized PRIVATE -fsanitize=address,undefined)
    add_sanitized(dragon_eyes_raced SANITIZED_THREADS -O0 -g -fsanitize=thread)
    target_link_options(dragon_eyes_raced PRIVATE -fsanitize=thread)
  endif()
endif()
target_compile_definitions(dragon_eyes_tests
                           PRIVATE SANITIZED_SOURCES="${CMAKE_CURRENT_SOURCE_DIR}/sanitized")

set(defects "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/defects")
add_test(NAME cli_scan COMMAND dragon-eyes scan "${defects}" --no-cache --fail-on=error)
set_tests_properties(cli_scan PROPERTIES WILL_FAIL ON)
add_test(NAME cli_clean COMMAND dragon-eyes scan "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/clean"
                                --no-cache --fail-on=info)
add_test(NAME cli_web COMMAND dragon-eyes scan "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/web/clean"
                              --no-cache --fail-on=info)
add_test(NAME cli_graph COMMAND dragon-eyes graph "${defects}" --include-only --no-cache)
set_tests_properties(cli_graph PROPERTIES PASS_REGULAR_EXPRESSION "digraph")
if(DRAGON_EYES_BUILD_EXAMPLES)
  add_test(NAME cli_plugin
           COMMAND dragon-eyes export "${defects}" --format=csv --no-cache --plugin
                   $<TARGET_FILE:dragon_eyes_example_plugin>)
  set_tests_properties(cli_plugin PROPERTIES PASS_REGULAR_EXPRESSION "file,line,rule,message")
endif()
add_test(NAME cli_profile COMMAND dragon-eyes profile $<TARGET_FILE:dragon_eyes_profiled> --project
                                  "${CMAKE_CURRENT_SOURCE_DIR}/profiled" --no-cache -- crash)
set_tests_properties(cli_profile PROPERTIES PASS_REGULAR_EXPRESSION "crashNull")
