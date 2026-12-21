#pragma once

#include <vector>

#include "ui/window.hpp"

#ifdef _WIN32
#include <map>
#else
#include <map>
#endif
#include <regex>
#include <set>  // IWYU pragma: keep

#include "config.hpp"
#include "core/platform.hpp"
#include "core/unused.hpp"

#if USE_WINDOW
inline int area(const Window& window) { return window.width * window.height; }
#endif

#ifdef SOME_OTHER_SYSTEM
inline int system() { return platform(); }
#endif

struct Engine {
    std::vector<int> values;
};
