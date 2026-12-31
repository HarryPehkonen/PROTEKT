#include "protekt/app/mission_text.hpp"

#include <cstddef>
#include <istream>
#include <string>

namespace protekt::app {

std::string_view trimmed(std::string_view text) {
    const std::size_t from = text.find_first_not_of(" \t\r");
    return from == std::string_view::npos
               ? std::string_view{}
               : text.substr(from, text.find_last_not_of(" \t\r") - from + 1);
}

std::string plain(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= ' ' && byte <= '~') {
            out += c;
        } else if (c == '\t') {
            out += ' ';
        } else if (byte >= 0xC0 || byte < 0x80) { // not the rest of a character already marked
            out += '?';
        }
    }
    return out;
}

std::string quoted_value(std::string_view text) {
    std::string value;
    if (!text.starts_with('"')) {
        return value;
    }
    for (std::size_t i = 1; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            ++i;
            value += text[i] == 'n' || text[i] == 't' ? ' ' : text[i];
        } else {
            value += text[i];
        }
    }
    return value;
}

MissionText read_mission_text(std::istream& in) {
    constexpr std::string_view kBlock = "\"\"\"";
    MissionText text;
    bool ours = false;
    bool in_block = false;
    std::string raw;
    while (std::getline(in, raw)) {
        const std::string_view line = trimmed(raw);
        if (in_block) {
            in_block = line.find(kBlock) == std::string_view::npos;
            continue;
        }
        if (line.starts_with('[')) {
            ours = line.starts_with("[mission]");
            continue;
        }
        const std::size_t equals = line.find('=');
        if (line.starts_with('#') || equals == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trimmed(line.substr(0, equals));
        const std::string_view value = trimmed(line.substr(equals + 1));
        if (value.starts_with(kBlock)) {
            in_block = value.find(kBlock, kBlock.size()) == std::string_view::npos;
            continue;
        }
        if (ours && key == "about") {
            text.about = plain(quoted_value(value));
        } else if (ours && key == "lesson") {
            text.lesson = plain(quoted_value(value));
        }
    }
    return text;
}

} // namespace protekt::app
