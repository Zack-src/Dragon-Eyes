// Lecture de la table remplie par l'agent.
#pragma once

#include "profile/agent/table.hpp"
#include "profile/capture.hpp"

namespace dragon_eyes {

/// Ajoute à `capture` les piles où de la mémoire a été allouée, ou un verrou attendu.
void addAllocations(const agent::Table& table, Capture& capture);

}  // namespace dragon_eyes
