#include "project/xml.hpp"

#include <array>
#include <cctype>
#include <utility>

namespace dragon_eyes::xml {

namespace {

constexpr int kMaxDepth = 200;

std::string decode(std::string_view text) {
    static constexpr std::array<std::pair<std::string_view, char>, 5> entities{
        {{"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}, {"&quot;", '"'}, {"&apos;", '\''}}};
    std::string result;
    for (std::size_t i = 0; i < text.size();) {
        bool matched = false;
        for (const auto& [entity, character] : entities) {
            if (text.substr(i).starts_with(entity)) {
                result += character;
                i += entity.size();
                matched = true;
                break;
            }
        }
        if (!matched) result += text[i++];
    }
    return result;
}

class Parser {
public:
    explicit Parser(std::string_view source) : source_(source) {}

    Element document() {
        Element holder;
        content(holder, 0);
        for (auto& child : holder.children) {
            if (!child.name.empty()) return std::move(child);
        }
        return {};
    }

private:
    bool at(std::string_view text) const { return source_.substr(position_).starts_with(text); }

    void skipPast(std::string_view text) {
        const auto end = source_.find(text, position_);
        position_ = end == std::string_view::npos ? source_.size() : end + text.size();
    }

    void content(Element& parent, int depth) {
        while (position_ < source_.size()) {
            if (at("</")) return;
            if (at("<!--")) {
                skipPast("-->");
            } else if (at("<![CDATA[")) {
                position_ += 9;
                const auto end = std::min(source_.find("]]>", position_), source_.size());
                parent.text += source_.substr(position_, end - position_);
                skipPast("]]>");
            } else if (at("<?") || at("<!")) {
                skipPast(">");
            } else if (at("<")) {
                if (depth > kMaxDepth) {
                    position_ = source_.size();
                    return;
                }
                parent.children.push_back(element(depth));
            } else {
                const auto end = std::min(source_.find('<', position_), source_.size());
                parent.text += decode(source_.substr(position_, end - position_));
                position_ = end;
            }
        }
    }

    Element element(int depth) {
        ++position_;  // '<'
        Element result;
        result.name = name();
        while (position_ < source_.size()) {
            skipSpaces();
            if (at("/>")) {
                position_ += 2;
                return result;
            }
            if (at(">")) {
                ++position_;
                content(result, depth + 1);
                skipPast(">");
                return result;
            }
            const std::string key = name();
            if (key.empty()) {
                ++position_;
                continue;
            }
            skipSpaces();
            if (!at("=")) continue;
            ++position_;
            skipSpaces();
            if (position_ >= source_.size()) break;
            const char quote = source_[position_++];
            const auto end = std::min(source_.find(quote, position_), source_.size());
            result.attributes[key] = decode(source_.substr(position_, end - position_));
            position_ = std::min(end + 1, source_.size());
        }
        return result;
    }

    std::string name() {
        const std::size_t start = position_;
        while (position_ < source_.size()) {
            const char c = source_[position_];
            if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_' && c != '-' &&
                c != '.' && c != ':') {
                break;
            }
            ++position_;
        }
        return std::string(source_.substr(start, position_ - start));
    }

    void skipSpaces() {
        while (position_ < source_.size() &&
               std::isspace(static_cast<unsigned char>(source_[position_])) != 0) {
            ++position_;
        }
    }

    std::string_view source_;
    std::size_t position_ = 0;
};

}  // namespace

Element parse(std::string_view source) {
    return Parser(source).document();
}

}  // namespace dragon_eyes::xml
