// Fonctions de bibliothèque qui produisent, transportent ou consomment des données sensibles.
#pragma once

#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "parser/clang_support.hpp"

namespace dragon_eyes {

/// Arguments [first, last[ concernés dans un appel.
struct ArgumentRange {
    static constexpr std::size_t kAll = std::numeric_limits<std::size_t>::max();
    std::size_t first = 0;
    std::size_t last = kAll;
};

std::vector<CXCursor> select(const std::vector<CXCursor>& arguments, ArgumentRange range);

struct Sink {
    FlowSink::Kind kind = FlowSink::Kind::Value;
    std::string detail;
    ArgumentRange arguments;
};

/// Danger présenté par cet appel à une fonction extérieure au projet, s'il en est un.
std::optional<Sink> findSink(CXCursor call, const std::string& name, const SourceText& source);

/// Arguments que la fonction remplit avec une entrée extérieure. Nul si aucun.
const ArgumentRange* findSource(const std::string& name);

/// Arguments que la fonction recopie dans le premier. Nul si aucun.
const ArgumentRange* findCopy(const std::string& name);

/// Vrai si le résultat ne révèle ni ne transmet rien de dangereux : longueur, empreinte, texte
/// échappé, nom de fichier sans son dossier...
bool isSafeResult(const std::string& name);

/// Flux vers l'écran ou un journal : `std::cerr << ...`, `qDebug() << ...`.
bool isLogStream(std::string_view stream);

}  // namespace dragon_eyes
