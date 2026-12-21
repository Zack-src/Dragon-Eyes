#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace clean {

/// Interface dont le destructeur est bien virtuel.
class Listener {
public:
    virtual ~Listener() = default;
    virtual void onPush(std::string_view item) = 0;
};

/// Code idiomatique : aucune règle ne doit se déclencher ici.
class Queue {
public:
    explicit Queue(std::string name) : name_(std::move(name)) {}

    void subscribe(std::unique_ptr<Listener> listener);
    void push(std::string item);
    std::optional<std::string> pop();
    const std::string& name() const { return name_; }

private:
    std::string name_;
    std::vector<std::string> items_;
    std::unordered_map<std::string, int> seen_;
    std::vector<std::unique_ptr<Listener>> listeners_;
};

}  // namespace clean
