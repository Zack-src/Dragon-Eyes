#include "util/files.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace dragon_eyes {

fs::path fromUtf8(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string toUtf8(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::optional<std::string> readFile(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return std::move(buffer).str();
}

bool writeFile(const fs::path& path, std::string_view content) {
    std::error_code error;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    return !out.fail();
}

fs::path normalized(const fs::path& path) {
    std::error_code error;
    fs::path result = fs::weakly_canonical(path, error);
    if (error) result = fs::absolute(path, error).lexically_normal();
    return result;
}

std::string lowercase(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    for (auto end = text.find(separator); end != std::string_view::npos;
         end = text.find(separator)) {
        parts.push_back(text.substr(0, end));
        text.remove_prefix(end + 1);
    }
    parts.push_back(text);
    return parts;
}

std::string relativeTo(const fs::path& root, const fs::path& path) {
    const fs::path relative = path.lexically_relative(root);
    if (relative.empty() || *relative.begin() == "..") return {};
    return toUtf8(relative);
}

namespace {

char fold(char c) {
#ifdef _WIN32
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#else
    return c;
#endif
}

}  // namespace

bool globMatch(std::string_view pattern, std::string_view text) {
    if (pattern.empty()) return text.empty();
    if (pattern.starts_with("**")) {
        std::string_view rest = pattern.substr(2);
        if (rest.starts_with('/') && globMatch(rest.substr(1), text)) return true;
        for (std::size_t i = 0; i <= text.size(); ++i) {
            if (globMatch(rest, text.substr(i))) return true;
        }
        return false;
    }
    if (pattern.front() == '*') {
        for (std::size_t i = 0; i <= text.size(); ++i) {
            if (globMatch(pattern.substr(1), text.substr(i))) return true;
            if (i < text.size() && text[i] == '/') return false;
        }
        return false;
    }
    if (text.empty()) return false;
    const bool same =
        pattern.front() == '?' ? text.front() != '/' : fold(pattern.front()) == fold(text.front());
    return same && globMatch(pattern.substr(1), text.substr(1));
}

bool isExcluded(const std::vector<std::string>& patterns, const std::string& relativePath) {
    const auto segments = split(relativePath, '/');
    for (std::string_view pattern : patterns) {
        while (pattern.ends_with('/')) pattern.remove_suffix(1);
        if (globMatch(pattern, relativePath)) return true;
        // Un motif désigne aussi tout ce que contient le dossier correspondant.
        for (std::size_t slash = relativePath.find('/'); slash != std::string::npos;
             slash = relativePath.find('/', slash + 1)) {
            if (globMatch(pattern, std::string_view(relativePath).substr(0, slash))) return true;
        }
        if (pattern.find('/') != std::string_view::npos) continue;
        for (const auto segment : segments) {
            if (globMatch(pattern, segment)) return true;
        }
    }
    return false;
}

bool isCFile(const fs::path& path) {
    return path.extension() == ".c";
}

bool isSourceFile(const fs::path& path) {
    static constexpr std::array extensions{".c", ".cpp", ".cc", ".cxx", ".c++"};
    return std::ranges::find(extensions, lowercase(toUtf8(path.extension()))) != extensions.end();
}

bool isHeaderFile(const fs::path& path) {
    static constexpr std::array extensions{".h",   ".hpp", ".hh",  ".hxx",
                                           ".h++", ".inl", ".ipp", ".tpp"};
    return std::ranges::find(extensions, lowercase(toUtf8(path.extension()))) != extensions.end();
}

bool isWebFile(const fs::path& path) {
    static constexpr std::array extensions{".js",  ".jsx", ".mjs", ".cjs",
                                           ".ts",  ".tsx", ".mts", ".cts"};
    return std::ranges::find(extensions, lowercase(toUtf8(path.extension()))) != extensions.end();
}

bool isNativeFile(const fs::path& path) {
    return isSourceFile(path) || isHeaderFile(path);
}

fs::path executableDirectory() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    return fs::path(buffer).parent_path();
#else
    std::error_code error;
    return fs::read_symlink("/proc/self/exe", error).parent_path();
#endif
}

const std::string& SourceCache::get(const std::string& relativePath) const {
    auto [it, inserted] = contents_.try_emplace(relativePath);
    if (inserted) it->second = readFile(root_ / fromUtf8(relativePath)).value_or("");
    return it->second;
}

}  // namespace dragon_eyes
