// Découpage lexical selon le langage du fichier.
#pragma once

#include <string_view>

#include "util/lexer.hpp"

namespace dragon_eyes {

/// lex() pour le C et le C++ ; pour le web, les feuilles de l'arbre syntaxique, qui seules
/// distinguent sans se tromper une expression régulière, un gabarit ou le texte d'un JSX.
LexedFile lexFile(std::string_view path, std::string_view source);

}  // namespace dragon_eyes
