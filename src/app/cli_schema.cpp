#include "protekt/app/cli_schema.hpp"

#include <cstddef>
#include <ostream>

namespace protekt::app::cli {

namespace {

constexpr std::array<std::string_view, 4> kKindNames{"exactly_one", "at_most_one", "excludes",
                                                     "requires"};

std::string joined(std::span<const std::string_view> words, std::string_view between) {
    std::string text;
    for (const std::string_view word : words) {
        text += text.empty() ? "" : between;
        text += word;
    }
    return text;
}

/// Puts `word` where the first `{}` of `text` is, if there is one.
void fill(std::string& text, std::string_view word) {
    constexpr std::string_view kBlank = "{}";
    if (const std::size_t at = text.find(kBlank); at != std::string::npos) {
        text.replace(at, kBlank.size(), word);
    }
}

std::string_view or_dash(std::string_view text) { return text.empty() ? "-" : text; }

} // namespace

std::string_view kind_name(Kind kind) { return kKindNames.at(static_cast<std::size_t>(kind)); }

std::optional<Kind> kind_named(std::string_view name) {
    const auto* const found = std::ranges::find(kKindNames, name);
    if (found == kKindNames.end()) {
        return std::nullopt;
    }
    return static_cast<Kind>(found - kKindNames.begin());
}

std::vector<std::string_view> members(std::string_view group, std::span<const Row> rows) {
    std::vector<std::string_view> names;
    for (const Row& row : rows) {
        if (row.group == group) {
            names.push_back(row.name);
        }
    }
    return names;
}

std::string sentence(const Rule& rule, std::span<const std::string_view> flags, bool with_why) {
    std::string text{rule.refusal};
    if (!flags.empty()) {
        if (is_group(rule.kind)) {
            fill(text, joined(flags.first(flags.size() - 1), ", "));
        }
        fill(text, flags.back());
    }
    if (with_why && !rule.why.empty()) {
        text += ": ";
        text += rule.why;
    }
    return text;
}

std::string group_conflict(std::string_view group, std::span<const std::string_view> given,
                           bool with_why, std::span<const Row> rows, std::span<const Rule> rules) {
    const auto was_given
        = [&given](std::string_view flag) { return std::ranges::find(given, flag) != given.end(); };
    for (const Rule& rule : rules) {
        if (rule.group != group) {
            continue;
        }
        if (is_group(rule.kind)) {
            std::vector<std::string_view> both = members(group, rows);
            std::erase_if(both, [&](std::string_view flag) { return !was_given(flag); });
            if (both.size() > 1) {
                return sentence(rule, both, with_why);
            }
            continue;
        }
        if (!was_given(rule.flags.front())) {
            continue;
        }
        const auto others = rule.flags.subspan(1);
        const auto other = std::ranges::find_if(others, was_given);
        if (rule.kind == Kind::Requires ? other == others.end() : other != others.end()) {
            const std::string_view named
                = rule.kind == Kind::Requires ? others.front() : std::string_view{*other};
            return sentence(rule, {&named, 1}, with_why);
        }
    }
    return {};
}

std::string group_rule(std::string_view group) {
    for (const Rule& rule : kRules) {
        if (is_group(rule.kind) && rule.group == group) {
            return sentence(rule, members(group));
        }
    }
    return {};
}

std::vector<OptionSpec> with_group_rules(std::span<const OptionSpec> entries,
                                         std::vector<std::string>& words) {
    words.clear();
    words.reserve(entries.size()); // the entries point into it
    std::vector<OptionSpec> all;
    for (const OptionSpec& entry : entries) {
        all.push_back(entry);
        const Row* row = find_row(entry.name);
        if (row != nullptr && !row->group.empty() && members(row->group).back() == row->name) {
            all.push_back({"", "", words.emplace_back(group_rule(row->group))});
        }
    }
    return all;
}

void print_options(std::ostream& out) {
    for (const Row& row : kRows) {
        out << row.name << '\t' << (row.operand.empty() ? "no" : "yes") << '\t';
        if (row.values_from.empty()) {
            out << or_dash(row.values);
        } else {
            out << "from " << row.values_from;
        }
        out << '\t' << or_dash(row.group) << '\t' << or_dash(row.fallback) << '\t' << row.text
            << '\n';
    }
    out << '\n';
    for (const Rule& rule : kRules) {
        const std::vector<std::string_view> group = members(rule.group);
        const std::span<const std::string_view> flags = is_group(rule.kind) ? group : rule.flags;
        // Of a list that one flag excludes, the sentence is about each: the blank stays in it.
        const bool each = !is_group(rule.kind) && rule.flags.size() > 2;
        out << kind_name(rule.kind) << '\t' << rule.group << '\t' << joined(flags, ",") << '\t'
            << sentence(rule, each ? std::span<const std::string_view>{} : flags) << '\n';
    }
}

} // namespace protekt::app::cli
