// API des plugins Dragon-Eyes.
//
// Un plugin est une bibliothèque partagée qui utilise DRAGON_EYES_PLUGIN pour
// enregistrer ses règles et ses exporteurs. Les objets C++ traversent la frontière :
// hôte et plugin doivent partager compilateur, configuration et bibliothèque
// standard, ce que vérifie la chaîne d'ABI au chargement.
#pragma once

#include <memory>
#include <ostream>
#include <string>

#include "dragon_eyes/rule.hpp"

#define DRAGON_EYES_STR2(x) #x
#define DRAGON_EYES_STR(x) DRAGON_EYES_STR2(x)

/// À incrémenter à chaque changement incompatible des en-têtes publics.
#define DRAGON_EYES_API_VERSION 6

#if defined(_MSC_VER)
#define DRAGON_EYES_ABI                                                                 \
    "v" DRAGON_EYES_STR(DRAGON_EYES_API_VERSION) "-msvc-toolset14-idl" DRAGON_EYES_STR( \
        _ITERATOR_DEBUG_LEVEL)
#define DRAGON_EYES_EXPORT __declspec(dllexport)
#elif defined(_LIBCPP_VERSION)
#define DRAGON_EYES_ABI "v" DRAGON_EYES_STR(DRAGON_EYES_API_VERSION) "-libc++"
#define DRAGON_EYES_EXPORT __attribute__((visibility("default")))
#else
#define DRAGON_EYES_ABI                                                        \
    "v" DRAGON_EYES_STR(DRAGON_EYES_API_VERSION) "-libstdc++" DRAGON_EYES_STR( \
        _GLIBCXX_USE_CXX11_ABI)
#define DRAGON_EYES_EXPORT __attribute__((visibility("default")))
#endif

namespace dragon_eyes {

/// Moteur d'export : `dragon-eyes export --format=<name>`.
class Exporter {
public:
    virtual ~Exporter() = default;
    virtual std::string name() const = 0;
    virtual void write(const Project& project, std::ostream& out) const = 0;
};

class PluginRegistry {
public:
    virtual ~PluginRegistry() = default;
    virtual void addRule(std::unique_ptr<Rule> rule) = 0;
    virtual void addExporter(std::unique_ptr<Exporter> exporter) = 0;
};

}  // namespace dragon_eyes

/// Point d'entrée du plugin : DRAGON_EYES_PLUGIN(registry) { registry.addRule(...); }
#define DRAGON_EYES_PLUGIN(registryName)                                 \
    extern "C" DRAGON_EYES_EXPORT const char* dragon_eyes_plugin_abi() { \
        return DRAGON_EYES_ABI;                                          \
    }                                                                    \
    extern "C" DRAGON_EYES_EXPORT void dragon_eyes_plugin_register(      \
        ::dragon_eyes::PluginRegistry& registryName)
