#include "core/engine.hpp"
#include "ui/window.hpp"

int main() {
    const Engine engine;
    return area(Window{1, 2}) + static_cast<int>(engine.values.size());
}
