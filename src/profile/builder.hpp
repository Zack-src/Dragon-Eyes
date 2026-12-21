// Transforme une mesure brute en profil rattaché aux fonctions du projet.
#pragma once

#include "dragon_eyes/model.hpp"
#include "profile/capture.hpp"

namespace dragon_eyes {

Profile buildProfile(const Capture& capture, const CaptureOptions& options, const Project& project);

}  // namespace dragon_eyes
