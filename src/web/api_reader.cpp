#include "web/api_reader.hpp"

#include <algorithm>

#include "web/api_routes.hpp"
#include "web/api_values.hpp"
#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

class Reader {
public:
    explicit Reader(std::string_view source) : values_(source), routes_(values_, facts_) {}

    ApiFacts run(TSNode root) {
        walk(root, [&](TSNode node) { declare(node); });
        walk(root, [&](TSNode node) {
            if (typeOf(node) == "call_expression") call(node);
            if (typeOf(node) == "string" || typeOf(node) == "template_string") literal(node);
        });
        return std::move(facts_);
    }

private:
    void declare(TSNode node) {
        if (typeOf(node) == "variable_declarator") declareVariable(node);
        if (isFunction(node)) declareMiddleware(node);
        routes_.declare(node);
    }

    void declareMiddleware(TSNode node) {
        const auto parameters = values_.parametersOf(node);
        const bool passes = std::ranges::any_of(parameters, [](const std::string& name) {
            return name == "next" || name == "_next";
        });
        if (parameters.size() >= 3 && passes) facts_.middlewares.insert(values_.nameOf(node));
    }

    void declareVariable(TSNode node) {
        const std::string name = values_.text(field(node, "name"));
        const TSNode value = unwrapped(field(node, "value"));
        const std::string_view type = typeOf(value);
        if (type == "string" || type == "template_string" || type == "binary_expression") {
            values_.remember(name, value);
        }
        if (type != "call_expression") return;
        const std::string callee = values_.text(field(value, "function"));
        if (callee == "Router" || callee == "express.Router") facts_.routers.insert(name);
        if (callee == "express") facts_.applications.insert(name);
        if (callee == "axios.create") {
            const auto arguments = named(field(value, "arguments"));
            facts_.clients[name] =
                arguments.empty() ? UrlParts{} : property(arguments.front(), "baseURL");
        }
    }

    UrlParts property(TSNode object, std::string_view key) const {
        for (const TSNode pair : named(object)) {
            if (typeOf(pair) == "pair" && values_.text(field(pair, "key")) == key) {
                return values_.url(field(pair, "value"));
            }
        }
        return {};
    }

    void literal(TSNode node) {
        const UrlParts parts = values_.url(node);
        std::string path;
        for (const UrlPart& each : parts) {
            path += each.kind == UrlPart::Kind::Text ? each.text : std::string(1, '\x01');
        }
        if (path.starts_with('/') && path.size() > 1) {
            facts_.literals.emplace_back(path, ts_node_start_byte(node));
        }
    }

    void call(TSNode node) {
        const TSNode callee = field(node, "function");
        const std::vector<TSNode> arguments = named(field(node, "arguments"));
        if (arguments.empty()) return;
        std::string object;
        std::string name;
        if (typeOf(callee) == "identifier") {
            name = values_.text(callee);
        } else if (typeOf(callee) == "member_expression") {
            object = values_.text(field(callee, "object"));
            name = values_.text(field(callee, "property"));
        } else {
            return;
        }
        if (!object.empty() && routes_.read(object, name, arguments)) return;
        request(node, object, name, arguments);
    }

    void request(TSNode node, const std::string& object, const std::string& name,
                 const std::vector<TSNode>& arguments) {
        const bool direct = name == "fetch" || name == "axios";
        const bool member = !object.empty() && isVerb(name);
        if (!object.empty() && !member && !(direct && (object == "window" ||
                                                       object == "globalThis"))) {
            return;
        }
        ApiCall found;
        found.object = object;
        found.name = name;
        found.line = lineOf(node);
        found.column = ts_node_start_point(node).column + 1;
        for (std::size_t i = 0; i < arguments.size() && i < 3; ++i) {
            found.args.push_back(values_.argument(arguments[i], found.function));
        }
        if (direct || isPathLike(found.args.front().url)) facts_.calls.push_back(std::move(found));
    }

    Values values_;
    ApiFacts facts_;
    RouteReader routes_;
};

}  // namespace

ApiFacts readApi(TSNode root, std::string_view source) {
    return Reader(source).run(root);
}

}  // namespace dragon_eyes::web
