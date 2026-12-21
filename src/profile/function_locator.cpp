#include "profile/function_locator.hpp"

#include <algorithm>

#include "util/files.hpp"

namespace dragon_eyes {

FunctionLocator::FunctionLocator(const Project& project) : root_(fromUtf8(project.root)) {
    for (const auto& file : project.files) files_.emplace(lowercase(file.path), file.path);
    for (const auto& function : project.functions) {
        if (function.isDefinition) {
            functions_[lowercase(function.location.file)].push_back(&function);
        }
    }
}

std::string FunctionLocator::projectFile(const std::string& file) const {
    if (file.empty()) return {};
    const std::filesystem::path path = fromUtf8(file);
    if (path.is_absolute()) {
        const std::string relative = relativeTo(root_, normalized(path));
        return files_.contains(lowercase(relative)) ? relative : std::string{};
    }
    // Compilé avec un chemin relatif à un dossier inconnu : on compare la fin, sans deviner si
    // plusieurs fichiers conviennent.
    std::string tail = lowercase(toUtf8(path.lexically_normal()));
    while (tail.starts_with("../")) tail.erase(0, 3);
    std::string found;
    for (const auto& [key, real] : files_) {
        if (key != tail && !key.ends_with("/" + tail)) continue;
        if (!found.empty()) return {};
        found = real;
    }
    return found;
}

const FunctionInfo* FunctionLocator::functionAt(const std::string& file, unsigned line) const {
    const auto candidates = functions_.find(lowercase(file));
    if (candidates == functions_.end()) return nullptr;
    const FunctionInfo* best = nullptr;
    for (const FunctionInfo* function : candidates->second) {
        const bool inside = line >= function->location.line && line <= function->endLine;
        // La plus courte : une méthode de classe locale plutôt que la fonction qui l'entoure.
        const bool tighter = best == nullptr || function->metrics.lines < best->metrics.lines;
        if (inside && tighter) best = function;
    }
    return best;
}

bool FunctionLocator::locate(StackFrame& frame, const FunctionInfo** function) const {
    const std::string file = projectFile(frame.file);
    if (file.empty()) return false;
    frame.file = file;
    const FunctionInfo* found = functionAt(file, frame.line);
    if (found != nullptr) {
        frame.function = found->qualifiedName;
        frame.functionId = found->id;
    }
    if (function != nullptr) *function = found;
    return true;
}

}  // namespace dragon_eyes
