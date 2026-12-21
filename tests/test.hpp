// Mini-cadre de test, sans dépendance.
#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <type_traits>
#include <vector>

namespace test {

struct Case {
    std::string name;
    std::function<void()> body;
};

inline std::vector<Case>& cases() {
    static std::vector<Case> list;
    return list;
}

inline int& failures() {
    static int count = 0;
    return count;
}

struct Registration {
    Registration(std::string name, std::function<void()> body) {
        cases().push_back({std::move(name), std::move(body)});
    }
};

inline void check(bool condition, const std::string& text, const char* file, int line) {
    if (condition) return;
    ++failures();
    std::cerr << "  " << file << ':' << line << " : " << text << '\n';
}

template <typename A, typename B>
void checkEqual(const A& actual, const B& expected, const char* text, const char* file, int line) {
    if constexpr (std::is_floating_point_v<A>) {
        if (std::abs(actual - expected) < 1e-9) return;
    } else {
        if (actual == expected) return;
    }
    ++failures();
    std::cerr << "  " << file << ':' << line << " : " << text << " : obtenu « " << actual
              << " », attendu « " << expected << " »\n";
}

}  // namespace test

#define TEST_JOIN2(a, b) a##b
#define TEST_JOIN(a, b) TEST_JOIN2(a, b)
#define TEST(name) TEST_EXPAND(name, TEST_JOIN(testCase, __LINE__))
#define TEST_EXPAND(name, id) TEST_IMPL(name, id)
#define TEST_IMPL(name, id)                                       \
    static void id();                                             \
    static const ::test::Registration id##Registration(name, id); \
    static void id()
#define CHECK(condition) ::test::check((condition), #condition, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected) \
    ::test::checkEqual((actual), (expected), #actual, __FILE__, __LINE__)
