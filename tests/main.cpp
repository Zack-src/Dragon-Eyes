#include <exception>

#include "test.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

int main() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    int failed = 0;
    for (const auto& testCase : test::cases()) {
        const int before = test::failures();
        try {
            testCase.body();
        } catch (const std::exception& error) {
            ++test::failures();
            std::cerr << "  exception : " << error.what() << '\n';
        }
        if (test::failures() == before) continue;
        ++failed;
        std::cerr << "ÉCHEC " << testCase.name << '\n';
    }
    std::cout << test::cases().size() - static_cast<std::size_t>(failed) << " / "
              << test::cases().size() << " tests réussis\n";
    return failed == 0 ? 0 : 1;
}
