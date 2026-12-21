# Langages du moteur générique. En ajouter un : une ligne ici et sa fiche dans
# resources/languages/<nom>.json.
#   nom | dépôt tree-sitter | version | SHA-256 | dossier de la grammaire | fonction C
set(dragon_eyes_languages
    "python|tree-sitter-python|0.25.0|4609a3665a620e117acf795ff01b9e965880f81745f287a16336f4ca86cf270c|.|python"
    "go|tree-sitter-go|0.25.0|2dc241b97872c53195e01b86542b411a3c1a6201d9c946c78d5c60c063bba1ef|.|go"
    "java|tree-sitter-java|0.23.5|cb199e0faae4b2c08425f88cbb51c1a9319612e7b96315a174a624db9bf3d9f0|.|java"
    "rust|tree-sitter-rust|0.24.2|061e90a539a55a6aa65dceb0ad6425c50ab1a6e3e6d4ba430e2795ed4550f10e|.|rust"
    "csharp|tree-sitter-c-sharp|0.25.0|613356ba6dcc0fe0c4e56267980b6612b7c10af039842ffe57ae005ab3e78b80|.|c_sharp"
    "php|tree-sitter-php|0.25.2|3278e2454581261adea5c27bdbc41f7051deaf748a44d6436545b50ce5c70794|php|php")

set(sheet_sources "")
set(sheet_declarations "")
set(sheet_entries "")
foreach(language IN LISTS dragon_eyes_languages)
  string(REPLACE "|" ";" parts "${language}")
  list(GET parts 0 name)
  list(GET parts 1 repository)
  list(GET parts 2 version)
  list(GET parts 3 hash)
  list(GET parts 4 folder)
  list(GET parts 5 symbol)

  fetch_tree_sitter(tree_sitter_${symbol} ${repository} ${version} ${hash})
  set(grammar "${tree_sitter_${symbol}_SOURCE_DIR}/${folder}/src")
  target_sources(dragon_eyes_grammars PRIVATE "${grammar}/parser.c")
  if(EXISTS "${grammar}/scanner.c")
    target_sources(dragon_eyes_grammars PRIVATE "${grammar}/scanner.c")
    # Voir TreeSitter.cmake : en-têtes partagés hors du dossier (PHP).
    set_source_files_properties("${grammar}/scanner.c" TARGET_DIRECTORY dragon_eyes_grammars
                                PROPERTIES INCLUDE_DIRECTORIES "${grammar}")
  endif()
  install(FILES "${tree_sitter_${symbol}_SOURCE_DIR}/LICENSE" RENAME tree-sitter-${name}.txt
          DESTINATION share/licenses/dragon-eyes)

  set(sheet "${CMAKE_CURRENT_SOURCE_DIR}/resources/languages/${name}.json")
  set(output "${CMAKE_CURRENT_BINARY_DIR}/sheet_${name}.cpp")
  add_custom_command(
    OUTPUT "${output}"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=${sheet}" "-DOUTPUT=${output}" -DNAME=kSheet_${symbol} -P
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake"
    DEPENDS "${sheet}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake"
    VERBATIM)
  list(APPEND sheet_sources "${output}")
  string(APPEND sheet_declarations
         "extern \"C\" const TSLanguage* tree_sitter_${symbol}(void);\n"
         "namespace dragon_eyes {\n"
         "extern const unsigned char kSheet_${symbol}[];\n"
         "extern const std::size_t kSheet_${symbol}Size;\n"
         "}\n")
  string(APPEND sheet_entries
         "        {dragon_eyes::kSheet_${symbol}, &dragon_eyes::kSheet_${symbol}Size, "
         "tree_sitter_${symbol}},\n")
endforeach()

set(registry "${CMAKE_CURRENT_BINARY_DIR}/language_registry.cpp")
file(CONFIGURE OUTPUT "${registry}" CONTENT
"// Produit par cmake/Languages.cmake.
#include \"generic/language.hpp\"

@sheet_declarations@
namespace dragon_eyes::generic {
std::vector<Sheet> embeddedSheets() {
    return {
@sheet_entries@    };
}
}
" @ONLY)
list(APPEND sheet_sources "${registry}")
