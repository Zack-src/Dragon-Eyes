// Mauvaises pratiques, et leurs variantes correctes. Les noms servent aux tests.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "vendor.hpp"

// --- Secrets (fictifs) -----------------------------------------------------------------
bool secretAssigned() {
    const std::string password = "hunter2!pass";
    return password.empty();
}
bool secretCompared(const std::string& password) { return password == "S3same-ouvre"; }
const char* secretInUrl() { return "postgres://admin:s3cr3t@db.internal/app"; }
const char* secretPrivateKey() { return "-----BEGIN RSA PRIVATE KEY-----"; }

bool checkSecret(const char* text) { return text != nullptr; }
bool noSecretCall() { return checkSecret("Azerty-12"); }
const char* noSecretLabel() {
    const char* passwordLabel = "Mot2passe";
    return passwordLabel;
}
const char* noSecretName() {
    const char* access_token = "access_token";
    return access_token;
}
const char* noSecretPlaceholder() {
    const char* api_key = "<YOUR-KEY-42>";
    return api_key;
}

// --- Cryptographie et TLS --------------------------------------------------------------
const void* weakHash() { return EVP_md5(); }
const void* weakMode() { return EVP_aes_256_ecb(); }
const void* strongHash() { return EVP_sha256(); }

int tlsDisabled(void* handle) { return curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 0L); }
int tlsEnabled(void* handle) { return curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L); }

const char* cleartext() { return "http://api.vendor.io/v1"; }
const char* encrypted() { return "https://api.vendor.io/v1"; }
const char* xmlNamespace() { return "http://www.w3.org/2000/svg"; }

unsigned makeSessionToken() {
    std::mt19937 generator(42);
    return generator();
}
unsigned rollDice() {
    std::mt19937 generator(42);
    return generator() % 6;
}

// --- Résultats ignorés -----------------------------------------------------------------
int ignoredRead(std::FILE* file) {
    char buffer[16] = {};
    std::fread(buffer, 1, sizeof(buffer), file);
    return buffer[0];
}
int ignoredInBranch(std::FILE* file) {
    char buffer[16] = {};
    if (file != nullptr) std::fread(buffer, 1, sizeof(buffer), file);
    return buffer[0];
}
void ignoredNodiscard() { importantResult(); }

int checkedRead(std::FILE* file) {
    char buffer[16] = {};
    if (std::fread(buffer, 1, sizeof(buffer), file) == 0) return -1;
    return buffer[0];
}
int deliberatelyIgnored(std::FILE* file) {
    char buffer[16] = {};
    static_cast<void>(std::fread(buffer, 1, sizeof(buffer), file));
    return buffer[0];
}

template <typename Writer>
void callsParameter(const Writer& write) {
    write(1);
}

// --- Performance -----------------------------------------------------------------------
std::vector<int> growsInRange(const std::vector<int>& values) {
    std::vector<int> doubled;
    for (const int value : values) doubled.push_back(value * 2);
    return doubled;
}
std::vector<int> growsInCounted(int count) {
    std::vector<int> squares;
    for (int i = 0; i < count; ++i) squares.emplace_back(i * i);
    return squares;
}

std::vector<int> reserved(const std::vector<int>& values) {
    std::vector<int> doubled;
    doubled.reserve(values.size());
    for (const int value : values) doubled.push_back(value * 2);
    return doubled;
}
std::vector<int> growsSometimes(const std::vector<int>& values) {
    std::vector<int> positive;
    for (const int value : values) {
        if (value > 0) positive.push_back(value);
    }
    return positive;
}
std::vector<int> growsAfterSkip(const std::vector<int>& values) {
    std::vector<int> positive;
    for (const int value : values) {
        if (value <= 0) continue;
        positive.push_back(value);
    }
    return positive;
}
std::vector<int> growsUnknown(int value) {
    std::vector<int> digits;
    while (value > 0) {
        digits.push_back(value % 10);
        value /= 10;
    }
    return digits;
}

class ThrowingMove {
public:
    ThrowingMove() = default;
    ThrowingMove(const ThrowingMove&) = default;
    ThrowingMove(ThrowingMove&& other) : name_(std::move(other.name_)) {}

private:
    std::string name_;
};

class SafeMove {
public:
    SafeMove() = default;
    SafeMove(const SafeMove&) = default;
    SafeMove(SafeMove&& other) noexcept : name_(std::move(other.name_)) {}
    SafeMove& operator=(SafeMove&&) = default;

private:
    std::string name_;
};

/// Non copiable : std::vector n'a pas d'autre choix que de déplacer.
class OnlyMovable {
public:
    OnlyMovable() = default;
    OnlyMovable(OnlyMovable&& other) : name_(std::move(other.name_)) {}

private:
    std::string name_;
};

struct Padded {
    bool first;
    double value;
    bool second;
    double other;
    bool third;
};

struct Packed {
    double value;
    double other;
    bool first;
    bool second;
    bool third;
};

int main() {
    ThrowingMove throwing;
    ThrowingMove moved(std::move(throwing));
    OnlyMovable movable;
    OnlyMovable movedToo(std::move(movable));
    callsParameter([](int) {});
    SafeMove safe;
    SafeMove safelyMoved(std::move(safe));
    return static_cast<int>(sizeof(Padded) - sizeof(Packed));
}
