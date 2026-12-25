// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/router.hpp>

#include <algorithm>
#include <optional>

namespace dc::server {

/// One part of the paths.
struct Router::Node {
    /// A route and the names of its parts. Two routes of one path can have different names.
    struct End {
        Route route;
        std::vector<std::string> names;
    };

    std::vector<std::pair<std::string, std::unique_ptr<Node>>> children;  ///< The parts with text, sorted.
    std::unique_ptr<Node> any;                                            ///< The part with a name.
    std::vector<std::unique_ptr<End>> ends;                               ///< The routes that end here.

    /// Gives the place of a child in the sorted list.
    auto place(std::string_view text) {
        return std::ranges::lower_bound(children, text, {},
                                        [](const auto& child) { return std::string_view(child.first); });
    }

    /// Gives the route of a method, or null.
    const End* end_of(std::string_view method) const {
        const auto it = std::ranges::find_if(ends, [method](const auto& e) { return e->route.method == method; });
        return it != ends.end() ? it->get() : nullptr;
    }
};

namespace {

/// Takes the next part of a path, which starts with "/". Gives the part and removes it from the path.
std::string_view next_part(std::string_view& path) {
    path.remove_prefix(1);
    const usize end = (std::min)(path.find('/'), path.size());
    const std::string_view part = path.substr(0, end);
    path.remove_prefix(end);
    return part;
}

/// Tells if a part of a pattern has a name.
bool is_name(std::string_view part) {
    return part.size() > 2 && part.front() == '{' && part.back() == '}';
}

}  // namespace

/// Makes the root. The node is complete only in this file, so these functions are here.
Router::Router() : root_(std::make_unique<Node>()) {}
/// Releases the tree.
Router::~Router() = default;
/// Takes the tree.
Router::Router(Router&& other) noexcept = default;
/// Takes the tree.
Router& Router::operator=(Router&& other) noexcept = default;

/// Makes the missing nodes of the pattern.
Router& Router::add(Route route) {
    const std::string label = route.method + " " + route.pattern;
    if (!route.pattern.starts_with('/') || route.method.empty() || !route.handler) {
        problem_ = problem_.empty() ? "The route \"" + label + "\" is not complete." : problem_;
        return *this;
    }
    Node* node = root_.get();
    std::vector<std::string> names;
    std::string_view rest = route.pattern;
    while (!rest.empty()) {
        const std::string_view part = next_part(rest);
        if (is_name(part)) {
            names.emplace_back(part.substr(1, part.size() - 2));
            if (!node->any) {
                node->any = std::make_unique<Node>();
            }
            node = node->any.get();
            continue;
        }
        auto it = node->place(part);
        if (it == node->children.end() || it->first != part) {
            it = node->children.emplace(it, std::string(part), std::make_unique<Node>());
        }
        node = it->second.get();
    }
    if (!route.channel.empty() && std::ranges::find(names, route.channel) == names.end()) {
        problem_ = problem_.empty() ? "The route \"" + label + "\" does not have its channel." : problem_;
        return *this;
    }
    if (node->end_of(route.method) != nullptr) {
        problem_ = problem_.empty() ? "The route \"" + label + "\" is there two times." : problem_;
        return *this;
    }
    max_body_ = (std::max)(max_body_, route.max_body);
    node->ends.push_back(std::make_unique<Node::End>(Node::End{std::move(route), std::move(names)}));
    return *this;
}

/// Gives the text that add() kept.
Result<void> Router::check() const {
    if (!problem_.empty()) {
        return fail(ErrorCode::internal, problem_);
    }
    return {};
}

/// Walks the tree. The values of the named parts go to a list, and get their names at the end.
Router::Match Router::find(std::string_view method, std::string_view path) const {
    Match match;
    if (!path.starts_with('/')) {
        return match;
    }
    std::vector<std::string> values;
    // Goes back when a part with text has no route below it, but a part with a name can have one.
    const auto walk = [&values](const auto& self, Node& node, std::string_view rest) -> const Node* {
        if (rest.empty()) {
            return node.ends.empty() ? nullptr : &node;
        }
        const std::string_view raw = next_part(rest);
        std::optional<std::string> decoded;
        std::string_view part = raw;
        if (raw.find('%') != std::string_view::npos) {
            decoded = decode_percent(raw);
            if (!decoded) {
                return nullptr;
            }
            part = *decoded;
        }
        if (const auto it = node.place(part); it != node.children.end() && it->first == part) {
            if (const Node* found = self(self, *it->second, rest)) {
                return found;
            }
        }
        if (node.any && !part.empty()) {
            values.emplace_back(part);
            if (const Node* found = self(self, *node.any, rest)) {
                return found;
            }
            values.pop_back();
        }
        return nullptr;
    };
    const Node* node = walk(walk, *root_, path);
    if (node == nullptr) {
        return match;
    }
    const Node::End* end = node->end_of(method);
    if (end == nullptr && method == "HEAD") {
        end = node->end_of("GET");
    }
    if (end == nullptr) {
        for (const auto& e : node->ends) {
            match.allow += (match.allow.empty() ? "" : ", ") + e->route.method;
        }
        if (node->end_of("GET") != nullptr && node->end_of("HEAD") == nullptr) {
            match.allow += ", HEAD";
        }
        return match;
    }
    match.route = &end->route;
    match.params.reserve(values.size());
    for (usize i = 0; i < values.size(); ++i) {
        match.params.emplace_back(end->names[i], std::move(values[i]));
    }
    return match;
}

}  // namespace dc::server
