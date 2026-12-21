# tree-sitter et ses grammaires (licence MIT), pour tout ce qui n'est ni C ni C++.
# Versions figées et vérifiées par leur empreinte ; seuls leurs fichiers C sont compilés.
include(FetchContent)

macro(fetch_tree_sitter name repository version hash)
  FetchContent_Declare(
    ${name}
    URL "https://github.com/tree-sitter/${repository}/archive/refs/tags/v${version}.tar.gz"
    URL_HASH SHA256=${hash}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    # Sans CMakeLists à cet endroit, rien de leur système de build n'est exécuté.
    SOURCE_SUBDIR dragon-eyes-none)
  FetchContent_MakeAvailable(${name})
endmacro()

fetch_tree_sitter(tree_sitter tree-sitter 0.26.9
                  8e14780500933f43d86662fcaa1b0ce99ebe9c220f4680bc929dce09a0e0cfc6)
fetch_tree_sitter(tree_sitter_javascript tree-sitter-javascript 0.25.0
                  9712fc283d3dc01d996d20b6392143445d05867a7aad76fdd723824468428b86)
fetch_tree_sitter(tree_sitter_typescript tree-sitter-typescript 0.23.2
                  2c4ce711ae8d1218a3b2f899189298159d672870b5b34dff5d937bed2f3e8983)

set(typescript "${tree_sitter_typescript_SOURCE_DIR}")
add_library(
  dragon_eyes_grammars STATIC
  "${tree_sitter_SOURCE_DIR}/lib/src/lib.c"
  "${tree_sitter_javascript_SOURCE_DIR}/src/parser.c"
  "${tree_sitter_javascript_SOURCE_DIR}/src/scanner.c"
  "${typescript}/typescript/src/parser.c"
  "${typescript}/typescript/src/scanner.c"
  "${typescript}/tsx/src/parser.c"
  "${typescript}/tsx/src/scanner.c")
# Les scanners partagent un en-tête hors de leur dossier, qui inclut « tree_sitter/parser.h » :
# MSVC le retrouve en remontant les inclusions, GCC et Clang seulement si on le leur dit.
foreach(dialect typescript tsx)
  set_source_files_properties("${typescript}/${dialect}/src/scanner.c"
                              PROPERTIES INCLUDE_DIRECTORIES "${typescript}/${dialect}/src")
endforeach()
set_target_properties(dragon_eyes_grammars PROPERTIES C_STANDARD 11)
target_include_directories(dragon_eyes_grammars SYSTEM PUBLIC "${tree_sitter_SOURCE_DIR}/lib/include")
target_include_directories(dragon_eyes_grammars PRIVATE "${tree_sitter_SOURCE_DIR}/lib/src")
if(MSVC)
  target_compile_options(dragon_eyes_grammars PRIVATE /w /utf-8)
else()
  target_compile_options(dragon_eyes_grammars PRIVATE -w)
  target_compile_definitions(dragon_eyes_grammars PRIVATE _DEFAULT_SOURCE)
endif()
