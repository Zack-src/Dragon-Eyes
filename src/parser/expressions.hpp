// Questions simples posées à une expression ou à un type.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "parser/clang_support.hpp"

namespace dragon_eyes {

using NameSet = std::unordered_set<std::string_view>;

/// Nom de la fonction appelée. `__builtin_x` et `x` désignent la même fonction C.
std::string simpleName(CXCursor call);

std::vector<CXCursor> argumentsOf(CXCursor call);

/// Objet sur lequel une méthode est appelée.
std::optional<CXCursor> receiverOf(CXCursor call);

/// Nom canonique sans `const`, `class`, `struct` ni espaces de noms internes.
std::string plainTypeName(CXType type);

/// Vrai pour une chaîne de caractères, sous toutes ses formes.
bool isText(CXType type);
bool isArithmetic(CXType type);

bool isMapType(CXType type);

/// Types dont la copie alloue, ou objets volumineux du projet.
bool isExpensiveToCopy(CXType type);

/// Types dont la construction est notoirement coûteuse (analyse, locale, entropie).
bool isExpensiveToBuild(CXType type);

/// Vrai pour une variable à durée de vie statique hors fonction.
bool isGlobalVariable(CXCursor declaration);

/// Vrai si l'expression se réduit à cette variable.
bool refersTo(CXCursor expression, DeclKey variable);

}  // namespace dragon_eyes
