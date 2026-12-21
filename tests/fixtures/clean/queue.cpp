#include "queue.hpp"

#include <iostream>

namespace clean {

namespace {

class Printer final : public Listener {
public:
    void onPush(std::string_view item) override { std::cout << item << '\n'; }
};

}  // namespace

void Queue::subscribe(std::unique_ptr<Listener> listener) {
    listeners_.push_back(std::move(listener));
}

void Queue::push(std::string item) {
    ++seen_[item];
    for (const auto& listener : listeners_) listener->onPush(item);
    items_.push_back(std::move(item));
}

std::optional<std::string> Queue::pop() {
    if (items_.empty()) return std::nullopt;
    std::string last = std::move(items_.back());
    items_.pop_back();
    return last;
}

}  // namespace clean

int main(int argc, char** argv) {
    clean::Queue queue("demo");
    queue.subscribe(std::make_unique<clean::Printer>());
    for (int i = 1; i < argc; ++i) queue.push(argv[i]);
    while (const auto item = queue.pop()) std::cout << queue.name() << ' ' << *item << '\n';
    return 0;
}
