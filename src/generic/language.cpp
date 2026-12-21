#include "generic/language.hpp"

#include <algorithm>
#include <cstddef>

#include <nlohmann/json.hpp>

#include "util/files.hpp"

extern "C" {
const TSLanguage* tree_sitter_python(void);
}

namespace dragon_eyes {

// Fiches embarquées dans l'exécutable par CMake.
extern const unsigned char kPythonSheet[];
extern const std::size_t kPythonSheetSize;

namespace generic {

namespace {

using nlohmann::json;

Types types(const json& sheet, const char* key) {
    Types result;
    for (const auto& value : sheet.value(key, json::array())) {
        result.insert(value.get<std::string>());
    }
    return result;
}

std::vector<std::string> list(const json& sheet, const char* key) {
    return sheet.value(key, std::vector<std::string>{});
}

std::string text(const json& sheet, const char* key) {
    return sheet.value(key, std::string{});
}

void readStructure(const json& sheet, Language& language) {
    language.functions = types(sheet, "functions");
    language.anonymous = types(sheet, "anonymous");
    language.classes = types(sheet, "classes");
    language.decorated = types(sheet, "decorated");
    language.bases = text(sheet, "bases");
    language.self = types(sheet, "self");
    const json member = sheet.value("member", json::object());
    language.memberNode = text(member, "node");
    language.memberObject = text(member, "object");
    language.memberName = text(member, "name");
}

void readFlow(const json& sheet, Language& language) {
    language.branches = types(sheet, "branches");
    language.loops = types(sheet, "loops");
    language.flatBranches = types(sheet, "flatBranches");
    language.ternaries = types(sheet, "ternaries");
    language.elses = types(sheet, "elses");
    language.cases = types(sheet, "cases");
    language.logical = types(sheet, "logical");
    language.noop = types(sheet, "noop");
    language.comments = types(sheet, "comments");
    language.strings = types(sheet, "strings");
    language.catchClause = text(sheet, "catch");
}

void readLinks(const json& sheet, Language& language) {
    const json calls = sheet.value("calls", json::object());
    language.callNode = text(calls, "node");
    language.callee = text(calls, "callee");
    language.arguments = text(calls, "arguments");
    for (const auto& form : sheet.value("imports", json::array())) {
        language.imports.push_back({text(form, "node"), text(form, "module")});
    }
    language.importedName = text(sheet, "importedName");
    language.aliasedName = text(sheet, "aliasedName");
    language.packageFile = text(sheet, "packageFile");
    language.sourceFolders = list(sheet, "sourceFolders");
    language.privatePrefix = text(sheet, "privatePrefix");
    language.keepImport = text(sheet, "keepImport");
    language.guards = types(sheet, "guards");
}

void readSecurity(const json& sheet, Language& language) {
    const json security = sheet.value("security", json::object());
    language.dynamicCode = types(security, "dynamicCode");
    language.shell = types(security, "shell");
    language.query = types(security, "query");
    language.shellPrefix = text(security, "shellPrefix");
    language.shellArgument = text(security, "shellArgument");
    language.interpolation = text(security, "interpolation");
    language.concatenation = text(security, "concatenation");
    language.format = text(security, "format");
}

Language load(const unsigned char* data, std::size_t size, const TSLanguage* grammar) {
    const json sheet = json::parse(data, data + size);
    Language language;
    language.grammar = grammar;
    language.name = text(sheet, "name");
    language.extensions = list(sheet, "extensions");
    language.exclude = list(sheet, "exclude");
    readStructure(sheet, language);
    readFlow(sheet, language);
    readLinks(sheet, language);
    readSecurity(sheet, language);
    return language;
}

}  // namespace

const std::vector<Language>& languages() {
    // Un langage de plus : sa grammaire dans cmake/TreeSitter.cmake, sa fiche, et une ligne ici.
    static const std::vector<Language> all{
        load(kPythonSheet, kPythonSheetSize, tree_sitter_python())};
    return all;
}

const Language* languageOf(const std::filesystem::path& file) {
    const std::string extension = lowercase(toUtf8(file.extension()));
    for (const Language& language : languages()) {
        if (std::ranges::find(language.extensions, extension) != language.extensions.end()) {
            return &language;
        }
    }
    return nullptr;
}

}  // namespace generic
}  // namespace dragon_eyes
