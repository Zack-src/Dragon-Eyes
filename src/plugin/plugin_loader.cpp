#include "plugin/plugin_loader.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

#include "util/files.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

#ifdef _WIN32
constexpr const char* kExtension = ".dll";
#else
constexpr const char* kExtension = ".so";
#endif

using AbiFunction = const char* (*)();
using RegisterFunction = void (*)(PluginRegistry&);

/// La bibliothèque n'est jamais déchargée : ses objets vivent jusqu'à la fin du programme.
class Library {
public:
    explicit Library(const fs::path& file) {
#ifdef _WIN32
        handle_ =
            LoadLibraryExW(file.c_str(), nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
#else
        handle_ = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (handle_ == nullptr) {
            throw std::runtime_error("plugin impossible à charger : " + toUtf8(file));
        }
    }

    template <typename Function>
    Function symbol(const char* name) const {
#ifdef _WIN32
        // dragon-eyes-ignore: passage imposé par GetProcAddress, qui perd le type du symbole.
        void* address = reinterpret_cast<void*>(GetProcAddress(handle_, name));
#else
        void* address = dlsym(handle_, name);
#endif
        // dragon-eyes-ignore: la signature est garantie par la vérification de l'ABI.
        return reinterpret_cast<Function>(address);
    }

private:
#ifdef _WIN32
    HMODULE handle_ = nullptr;
#else
    void* handle_ = nullptr;
#endif
};

class Registry final : public PluginRegistry {
public:
    Registry(RuleSet& rules, ExporterSet& exporters) : rules_(rules), exporters_(exporters) {}
    void addRule(std::unique_ptr<Rule> rule) override { rules_.push_back(std::move(rule)); }
    void addExporter(std::unique_ptr<Exporter> exporter) override {
        exporters_.push_back(std::move(exporter));
    }

private:
    RuleSet& rules_;
    ExporterSet& exporters_;
};

}  // namespace

void loadPlugin(const fs::path& file, RuleSet& rules, ExporterSet& exporters) {
    const fs::path path = normalized(file);
    const Library library(path);
    const auto abi = library.symbol<AbiFunction>("dragon_eyes_plugin_abi");
    const auto registerPlugin = library.symbol<RegisterFunction>("dragon_eyes_plugin_register");
    if (abi == nullptr || registerPlugin == nullptr) {
        throw std::runtime_error(toUtf8(path) + " n'est pas un plugin Dragon-Eyes");
    }
    if (std::string(abi()) != DRAGON_EYES_ABI) {
        throw std::runtime_error("plugin incompatible : " + toUtf8(path) + " (ABI " + abi() +
                                 ", attendue " DRAGON_EYES_ABI ")");
    }
    Registry registry(rules, exporters);
    registerPlugin(registry);
}

std::vector<fs::path> installedPlugins() {
    std::vector<fs::path> plugins;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(executableDirectory() / "plugins", error)) {
        if (entry.path().extension() == kExtension) plugins.push_back(entry.path());
    }
    std::ranges::sort(plugins);
    return plugins;
}

}  // namespace dragon_eyes
