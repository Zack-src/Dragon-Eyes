#include "util/secret_names.hpp"

#include <algorithm>
#include <array>
#include <string>

#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// `passwordField`, `tokenUrl`... désignent autre chose que le secret lui-même.
bool describesSecret(const std::string& name) {
    return std::ranges::any_of(
        std::array{"field",  "name",    "label",  "header",  "path",  "url",  "file",
                   "prompt", "message", "format", "pattern", "regex", "env",  "param",
                   "type",   "prefix",  "title",  "text",    "hint",  "error"},
        [&](const char* word) { return name.ends_with(word); });
}

}  // namespace

bool namesCredential(std::string_view identifier) {
    const std::string name = lowercase(std::string(identifier));
    if (describesSecret(name)) return false;
    return std::ranges::any_of(
        std::array{"password", "passwd", "passphrase", "secret", "apikey", "api_key", "accesskey",
                   "access_key", "privatekey", "private_key", "credential", "authtoken",
                   "auth_token", "accesstoken", "access_token"},
        [&](const char* word) { return name.find(word) != std::string::npos; });
}

bool namesSecret(std::string_view identifier) {
    const std::string name = lowercase(std::string(identifier));
    return namesCredential(name) || name == "pwd" || name.ends_with("_pwd") || name == "token" ||
           name.ends_with("_token");
}

}  // namespace dragon_eyes
