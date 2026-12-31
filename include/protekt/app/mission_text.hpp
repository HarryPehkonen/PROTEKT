#pragma once

#include <iosfwd>
#include <string>
#include <string_view>

/// G192: THE PROSE OF A MISSION, for a listing. One reader for the two programs that show it:
/// `protekt-map missions` and the launcher, which links no protekt library and compiles this file.
namespace protekt::app {

/// Without the blanks at either end.
[[nodiscard]] std::string_view trimmed(std::string_view text);

/// Printable ASCII, which every terminal has and the launcher's font: any other character is one
/// `?`, and a tab a space.
[[nodiscard]] std::string plain(std::string_view text);

/// The string that opens `text`, its escapes undone; empty when it is not a string.
[[nodiscard]] std::string quoted_value(std::string_view text);

/// `about` and `lesson` of a `mission.toml`'s `[mission]`, each a one-line string, made `plain`;
/// empty when it is not written, or is a `"""` block. Only that much of the format is read: whether
/// the file is RIGHT is `read_mission_settings`'s to say.
struct MissionText {
    std::string about{};
    std::string lesson{};
};
[[nodiscard]] MissionText read_mission_text(std::istream& in);

} // namespace protekt::app
