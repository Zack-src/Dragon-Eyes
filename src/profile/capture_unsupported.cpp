#include <stdexcept>

#include "profile/capture.hpp"

namespace dragon_eyes {

Capture captureProgram(const CaptureOptions&) {
    throw std::runtime_error("profile n'est disponible que sous Windows x64 et Linux");
}

}  // namespace dragon_eyes
