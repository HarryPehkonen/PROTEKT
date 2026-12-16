#include "protekt/app/map_file.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>

#include "protekt/app/args.hpp"

namespace protekt::app {

namespace {

using world::Terrain;

constexpr std::string_view kRowsOpen = "\"\"\"";
constexpr int kMaxMaskSide = 8; ///< a `sim::SolidMask` is at most 8 x 8 (64 bits)

/// The header comment a generated map opens with: its `preamble`, written back as it was read.
constexpr std::string_view kGeneratedPreamble
    = "# PROTEKT map. Edit the rasters by hand; `protekt-map draw` shows what you made.\n"
      "# terrain: f flat, r rough, R ridge, c crater.  heights: integers, -512..512.\n"
      "# solid: # impassable, . open.  Row 0 is the north edge; column 0 the west.\n";

[[nodiscard]] char terrain_letter(Terrain terrain) noexcept {
    switch (terrain) {
    case Terrain::Flat:
        return 'f';
    case Terrain::Rough:
        return 'r';
    case Terrain::Ridge:
        return 'R';
    case Terrain::Crater:
        return 'c';
    }
    return 'f';
}

[[nodiscard]] bool terrain_from_letter(char letter, Terrain& terrain) noexcept {
    switch (letter) {
    case 'f':
        terrain = Terrain::Flat;
        return true;
    case 'r':
        terrain = Terrain::Rough;
        return true;
    case 'R':
        terrain = Terrain::Ridge;
        return true;
    case 'c':
        terrain = Terrain::Crater;
        return true;
    default:
        return false;
    }
}

[[nodiscard]] std::string quote(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + '"';
}

void append_rows(std::string& out, const std::vector<std::string>& rows) {
    out += "rows = \"\"\"\n";
    for (const std::string& row : rows) {
        out += row;
        out += '\n';
    }
    out += "\"\"\"\n";
}

// ---------------------------------------------------------------------------------------- reading

struct Entry {
    std::string key{};
    std::string text{}; ///< the value as written (a quoted string keeps its quotes)
    std::vector<std::string> rows{};
    int line{};
    bool is_rows{false};
};

struct Section {
    std::string name{};
    bool array{false};
    int line{};
    std::vector<Entry> entries{};
};

struct Failure {
    int line{};
    std::string message{};
};

[[nodiscard]] std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

/// What the reader keeps that is not a table: the comment lines before the first table header
/// (`MapDoc::preamble`), and the first comment line after it, which no document holds.
struct Remarks {
    std::string preamble{};
    int lost_comment_line{0};
};

/// Splits the text into sections of `key = value` entries, a `"""` value reading rows verbatim up
/// to the closing `"""`. No meaning is given to anything here.
[[nodiscard]] bool read_sections(std::string_view text, std::vector<Section>& sections,
                                 Remarks& remarks, Failure& failure) {
    std::istringstream in{std::string{text}};
    std::string raw;
    int line = 0;
    std::vector<std::string> opening; // every line before the first header, verbatim
    while (std::getline(in, raw)) {
        ++line;
        const std::string_view row = trim(raw);
        if (row.empty() || row.front() == '#') {
            if (sections.empty()) {
                if (!raw.empty() && raw.back() == '\r') {
                    raw.pop_back();
                }
                opening.push_back(raw);
            } else if (!row.empty() && remarks.lost_comment_line == 0) {
                remarks.lost_comment_line = line;
            }
            continue;
        }
        if (row.front() == '[') {
            const bool array = row.starts_with("[[");
            const std::string_view want_end = array ? "]]" : "]";
            if (!row.ends_with(want_end) || row.size() <= 2 * want_end.size()) {
                failure = {line, "a table header is [name] or [[name]]"};
                return false;
            }
            const std::string_view name
                = row.substr(want_end.size(), row.size() - 2 * want_end.size());
            sections.push_back(Section{std::string{name}, array, line, {}});
            continue;
        }
        if (sections.empty()) {
            failure = {line, "a key before any table header"};
            return false;
        }
        const std::size_t eq = row.find('=');
        if (eq == std::string_view::npos) {
            failure = {line, "expected 'key = value'"};
            return false;
        }
        Entry entry;
        entry.key = std::string{trim(row.substr(0, eq))};
        entry.text = std::string{trim(row.substr(eq + 1))};
        entry.line = line;
        if (entry.key.empty()) {
            failure = {line, "a value with no key"};
            return false;
        }
        if (entry.text == kRowsOpen) {
            entry.is_rows = true;
            bool closed = false;
            while (std::getline(in, raw)) {
                ++line;
                if (!raw.empty() && raw.back() == '\r') {
                    raw.pop_back();
                }
                if (trim(raw) == kRowsOpen) {
                    closed = true;
                    break;
                }
                entry.rows.push_back(raw);
            }
            if (!closed) {
                failure = {entry.line, "the \"\"\" that opens these rows is never closed"};
                return false;
            }
        }
        auto& list = sections.back().entries;
        if (std::any_of(list.begin(), list.end(),
                        [&](const Entry& other) { return other.key == entry.key; })) {
            failure = {entry.line, "'" + entry.key + "' is given twice in one table"};
            return false;
        }
        list.push_back(std::move(entry));
    }
    // The preamble is the opening lines up to the last comment: the blank lines between it and the
    // first table are the writer's one separating blank line, not the preamble's.
    while (!opening.empty() && trim(opening.back()).empty()) {
        opening.pop_back();
    }
    for (const std::string& kept : opening) {
        remarks.preamble += kept + '\n';
    }
    return true;
}

/// A section's entries, claimed one at a time so that what is left over can be refused.
class Fields {
public:
    Fields(const Section& section, Failure& failure) : section_(&section), failure_(&failure) {}

    /// Whether the section has `key` at all (for an optional one); claims nothing.
    [[nodiscard]] bool has(const std::string& key) const {
        return std::any_of(section_->entries.begin(), section_->entries.end(),
                           [&](const Entry& entry) { return entry.key == key; });
    }

    [[nodiscard]] const Entry* find(const std::string& key) {
        for (const Entry& entry : section_->entries) {
            if (entry.key == key) {
                used_.push_back(key);
                return &entry;
            }
        }
        *failure_ = {section_->line, "[" + section_->name + "] needs '" + key + "'"};
        return nullptr;
    }

    [[nodiscard]] bool integer(const std::string& key, int& value, int low, int high) {
        const Entry* entry = find(key);
        if (entry == nullptr) {
            return false;
        }
        long long parsed = 0;
        if (entry->is_rows || !parse_number(entry->text, parsed) || parsed < low || parsed > high) {
            *failure_ = {entry->line, "'" + key + "' wants an integer from " + std::to_string(low)
                                          + " to " + std::to_string(high)};
            return false;
        }
        value = static_cast<int>(parsed);
        return true;
    }

    [[nodiscard]] bool boolean(const std::string& key, bool& value) {
        const Entry* entry = find(key);
        if (entry == nullptr) {
            return false;
        }
        if (entry->text != "true" && entry->text != "false") {
            *failure_ = {entry->line, "'" + key + "' wants true or false"};
            return false;
        }
        value = entry->text == "true";
        return true;
    }

    [[nodiscard]] bool string(const std::string& key, std::string& value) {
        const Entry* entry = find(key);
        if (entry == nullptr) {
            return false;
        }
        const std::string& t = entry->text;
        if (entry->is_rows || t.size() < 2 || t.front() != '"' || t.back() != '"') {
            *failure_ = {entry->line, "'" + key + "' wants a double-quoted string"};
            return false;
        }
        value.clear();
        for (std::size_t i = 1; i + 1 < t.size(); ++i) {
            if (t[i] == '\\') {
                ++i;
                if (i + 1 >= t.size() || (t[i] != '"' && t[i] != '\\')) {
                    *failure_ = {entry->line, "'" + key + "': only \\\" and \\\\ are escapes"};
                    return false;
                }
            } else if (t[i] == '"') {
                *failure_
                    = {entry->line, "'" + key + "': a quote inside a string needs a backslash"};
                return false;
            }
            value += t[i];
        }
        return true;
    }

    /// The OPTIONAL `climate` key: absent leaves `value` as it was (Temperate, the look every map
    /// had before climates). Present, it is one of the game's climate names or the file is refused
    /// by name -- never a quiet fallback.
    [[nodiscard]] bool climate(game::Climate& value) {
        const auto at = std::find_if(section_->entries.begin(), section_->entries.end(),
                                     [](const Entry& entry) { return entry.key == "climate"; });
        if (at == section_->entries.end()) {
            return true;
        }
        std::string name;
        if (!string("climate", name)) {
            return false;
        }
        const std::optional<game::Climate> found = game::climate_from_name(name);
        if (!found.has_value()) {
            std::string known;
            for (int i = 0; i < static_cast<int>(game::kClimateCount); ++i) {
                known += (i == 0 ? "" : ", ");
                known += game::climate_name(static_cast<game::Climate>(i));
            }
            *failure_
                = {at->line, "unknown climate \"" + name + "\" (the climates are " + known + ")"};
            return false;
        }
        value = *found;
        return true;
    }

    /// G50: the OPTIONAL `time_of_day` key: absent leaves `value` as it was (Noon, the picture
    /// every map had before there was a time of day). Present, it is one of the presets or the file
    /// is refused by name, listing them -- never a quiet fallback to noon.
    [[nodiscard]] bool time_of_day(game::TimeOfDay& value) {
        const auto at = std::find_if(section_->entries.begin(), section_->entries.end(),
                                     [](const Entry& entry) { return entry.key == "time_of_day"; });
        if (at == section_->entries.end()) {
            return true;
        }
        std::string name;
        if (!string("time_of_day", name)) {
            return false;
        }
        const std::optional<game::TimeOfDay> found = game::time_of_day_from_name(name);
        if (!found.has_value()) {
            std::string known;
            for (int i = 0; i < static_cast<int>(game::kTimeOfDayCount); ++i) {
                known += (i == 0 ? "" : ", ");
                known += game::time_of_day_name(static_cast<game::TimeOfDay>(i));
            }
            *failure_ = {at->line, "unknown time_of_day \"" + name + "\" (the times of day are "
                                       + known + ")"};
            return false;
        }
        value = *found;
        return true;
    }

    /// G50: the OPTIONAL `day_length_minutes` key: absent leaves `value` (0, the time never moves).
    [[nodiscard]] bool day_length(int& value) {
        const auto at = std::find_if(section_->entries.begin(), section_->entries.end(),
                                     [](const Entry& e) { return e.key == "day_length_minutes"; });
        if (at == section_->entries.end()) {
            return true;
        }
        return integer("day_length_minutes", value, 0, game::kMaxDayLengthMinutes);
    }

    /// The OPTIONAL `pools` key (G29): absent leaves `none` unset (the map says nothing about
    /// pools); present, its one value is "none" or the file is refused by name.
    [[nodiscard]] bool pools_none(bool& none) {
        const auto at = std::find_if(section_->entries.begin(), section_->entries.end(),
                                     [](const Entry& entry) { return entry.key == "pools"; });
        if (at == section_->entries.end()) {
            return true;
        }
        std::string value;
        if (!string("pools", value)) {
            return false;
        }
        if (value != "none") {
            *failure_ = {at->line, "'pools' is \"none\" (a map that names pools lists [[pool]]s)"};
            return false;
        }
        none = true;
        return true;
    }

    [[nodiscard]] const std::vector<std::string>* rows() {
        const Entry* entry = find("rows");
        if (entry == nullptr) {
            return nullptr;
        }
        if (!entry->is_rows) {
            *failure_ = {entry->line, "'rows' wants a \"\"\" block"};
            return nullptr;
        }
        return &entry->rows;
    }

    [[nodiscard]] int line_of(const std::string& key) const {
        for (const Entry& entry : section_->entries) {
            if (entry.key == key) {
                return entry.line;
            }
        }
        return section_->line;
    }

    /// Every key the table has must have been asked for.
    [[nodiscard]] bool nothing_left() {
        for (const Entry& entry : section_->entries) {
            if (std::find(used_.begin(), used_.end(), entry.key) == used_.end()) {
                *failure_
                    = {entry.line, "unknown key '" + entry.key + "' in [" + section_->name + "]"};
                return false;
            }
        }
        return true;
    }

private:
    const Section* section_;
    Failure* failure_;
    std::vector<std::string> used_{};
};

[[nodiscard]] bool check_grid(const std::vector<std::string>& rows, int height, int line,
                              Failure& failure) {
    if (static_cast<int>(rows.size()) != height) {
        failure = {line, "expected " + std::to_string(height) + " rows, found "
                             + std::to_string(rows.size())};
        return false;
    }
    return true;
}

[[nodiscard]] bool read_terrain(const std::vector<std::string>& rows, int line, MapDoc& map,
                                Failure& failure) {
    if (!check_grid(rows, map.height, line, failure)) {
        return false;
    }
    for (int y = 0; y < map.height; ++y) {
        const std::string& row = rows[static_cast<std::size_t>(y)];
        if (static_cast<int>(row.size()) != map.width) {
            failure = {line + 1 + y, "this row has " + std::to_string(row.size())
                                         + " letters, the map is " + std::to_string(map.width)
                                         + " wide"};
            return false;
        }
        for (int x = 0; x < map.width; ++x) {
            if (!terrain_from_letter(row[static_cast<std::size_t>(x)],
                                     map.terrain[map.index(x, y)])) {
                failure = {line + 1 + y, std::string{"'"} + row[static_cast<std::size_t>(x)]
                                             + "' is not a terrain letter (f r R c)"};
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] bool read_heights(const std::vector<std::string>& rows, int line, MapDoc& map,
                                Failure& failure) {
    if (!check_grid(rows, map.height, line, failure)) {
        return false;
    }
    for (int y = 0; y < map.height; ++y) {
        std::istringstream cells{rows[static_cast<std::size_t>(y)]};
        std::string cell;
        int x = 0;
        while (cells >> cell) {
            int value = 0;
            if (x >= map.width || !parse_number(cell, value) || value < world::kMinHeight
                || value > world::kMaxHeight) {
                failure = {line + 1 + y, "'" + cell + "' is not a height from "
                                             + std::to_string(world::kMinHeight) + " to "
                                             + std::to_string(world::kMaxHeight)
                                             + ", or is one cell too many"};
                return false;
            }
            map.heights[map.index(x++, y)] = value;
        }
        if (x != map.width) {
            failure = {line + 1 + y, "this row has " + std::to_string(x) + " heights, the map is "
                                         + std::to_string(map.width) + " wide"};
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool read_solid(const std::vector<std::string>& rows, int line, MapDoc& map,
                              Failure& failure) {
    if (!check_grid(rows, map.height, line, failure)) {
        return false;
    }
    for (int y = 0; y < map.height; ++y) {
        const std::string& row = rows[static_cast<std::size_t>(y)];
        if (static_cast<int>(row.size()) != map.width) {
            failure
                = {line + 1 + y, "this row has " + std::to_string(row.size())
                                     + " tiles, the map is " + std::to_string(map.width) + " wide"};
            return false;
        }
        for (int x = 0; x < map.width; ++x) {
            const char c = row[static_cast<std::size_t>(x)];
            if (c != '#' && c != '.') {
                failure = {line + 1 + y, std::string{"'"} + c + "' is not # (solid) or . (open)"};
                return false;
            }
            map.solid[map.index(x, y)] = c == '#' ? 1 : 0;
        }
    }
    return true;
}

[[nodiscard]] bool read_volume(Fields& f, const MapDoc& map, MapVolume& volume, Failure& failure) {
    if (!f.integer("x", volume.x, 0, map.width - 1) || !f.integer("y", volume.y, 0, map.height - 1)
        || !f.boolean("turned", volume.turned) || !f.integer("base", volume.base, -4096, 4096)
        || !f.integer("top", volume.top, -4096, 4096)) {
        return false;
    }
    if (volume.top <= volume.base) {
        failure = {f.line_of("top"), "a volume's top must be above its base"};
        return false;
    }
    const Entry* entry = f.find("mask");
    if (entry == nullptr) {
        return false;
    }
    if (!entry->is_rows || entry->rows.empty()
        || static_cast<int>(entry->rows.size()) > kMaxMaskSide) {
        failure = {entry->line, "'mask' wants a \"\"\" block of 1 to 8 rows"};
        return false;
    }
    const std::size_t width = entry->rows.front().size();
    if (width == 0 || static_cast<int>(width) > kMaxMaskSide) {
        failure = {entry->line + 1, "a mask row is 1 to 8 tiles wide"};
        return false;
    }
    volume.mask_width = static_cast<int>(width);
    volume.mask_height = static_cast<int>(entry->rows.size());
    volume.mask_bits = 0;
    volume.levels.clear();
    bool digits = false;
    for (std::size_t ly = 0; ly < entry->rows.size(); ++ly) {
        const std::string& row = entry->rows[ly];
        if (row.size() != width) {
            failure = {entry->line + 1 + static_cast<int>(ly), "every mask row is the same width"};
            return false;
        }
        for (std::size_t lx = 0; lx < width; ++lx) {
            const char c = row[lx];
            const bool digit = c >= '0' && c <= '9';
            if (c != '#' && c != '.' && !digit) {
                failure = {entry->line + 1 + static_cast<int>(ly),
                           "a mask is # (full height), . (open) and 0-9 (a tile's height) only"};
                return false;
            }
            digits = digits || digit;
            volume.levels.push_back(static_cast<std::uint8_t>(c == '#' ? kMaskFullLevel
                                                              : digit  ? c - '0'
                                                                       : 0));
            if (c == '#' || (digit && c != '0')) {
                volume.mask_bits |= std::uint64_t{1} << (ly * width + lx);
            }
        }
    }
    if (!digits) {
        volume.levels.clear(); // the old form: every solid tile is the whole volume
    }
    return true;
}

/// One `[[scenery]]` (G49a). `blocking` and `turned` are optional; everything else is required.
[[nodiscard]] bool read_scenery(Fields& f, const MapDoc& map, MapScenery& plant, Failure& failure) {
    std::string kind;
    if (!f.string("kind", kind)) {
        return false;
    }
    const std::optional<game::SceneryKind> found = game::scenery_kind_from_name(kind);
    if (!found.has_value()) {
        failure
            = {f.line_of("kind"),
               "'kind' is \"tree\", \"rock\", \"shrub\", \"grass\", \"bush\" or \"thicket\", not \""
                   + kind + "\""};
        return false;
    }
    plant.kind = *found;
    if (!f.integer("x", plant.x, 0, map.width - 1) || !f.integer("y", plant.y, 0, map.height - 1)) {
        return false;
    }
    if (f.has("turned") && !f.integer("turned", plant.turned, 0, 3)) {
        return false;
    }
    if (f.has("blocking")) {
        std::string text;
        if (!f.string("blocking", text)) {
            return false;
        }
        if (!game::parse_scenery_blocking(text, plant.blocking)) {
            failure = {f.line_of("blocking"),
                       "'blocking' is \"none\" or \"vehicles\", \"bolts\", \"radar\" joined by "
                       "commas (parsed and not yet obeyed)"};
            return false;
        }
    }
    return f.nothing_left();
}

[[nodiscard]] MapParse fail(const Failure& failure) {
    MapParse parsed;
    parsed.error = failure.line > 0
                       ? "line " + std::to_string(failure.line) + ": " + failure.message
                       : failure.message;
    return parsed;
}

} // namespace

MapDoc generate_map(std::uint64_t seed, int size) {
    size = std::clamp(size, kMapMinSide, kMapMaxSide);
    MapDoc map;
    map.name = "seed " + std::to_string(seed);
    map.seed = seed;
    map.width = size;
    map.height = size;
    const auto cells = static_cast<std::size_t>(size) * static_cast<std::size_t>(size);
    map.terrain.resize(cells);
    map.heights.resize(cells);
    map.solid.assign(cells, 0);
    map.preamble = std::string{kGeneratedPreamble};
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const world::Tile tile = world::sample(seed, x, y);
            map.terrain[map.index(x, y)] = tile.terrain;
            map.heights[map.index(x, y)] = tile.height;
        }
    }
    // The bases the seed's own game plays, when the map holds them both.
    const sim::Scenario played = sim::skirmish(seed);
    const auto inside
        = [size](const std::array<int, 2>& base) { return base[0] < size && base[1] < size; };
    if (inside(played.bases[0]) && inside(played.bases[1])) {
        map.spawns.push_back({"player", played.bases[0][0], played.bases[0][1]});
        map.spawns.push_back({"enemy", played.bases[1][0], played.bases[1][1]});
        return map;
    }
    std::vector<world::Coord> spots;
    for (const world::Coord& spot : world::spawn_candidates(seed, 0, 0)) {
        if (spot.x < size && spot.y < size) {
            spots.push_back(spot);
        }
    }
    if (!spots.empty()) {
        map.spawns.push_back({"player", spots.front().x, spots.front().y});
    }
    if (spots.size() > 1) {
        map.spawns.push_back({"enemy", spots.back().x, spots.back().y});
    }
    return map;
}

std::string write_map(const MapDoc& map) {
    // The preamble verbatim, and one blank line between it and [map] (none when there is no
    // preamble, so a file that opens on `[map]` is canonical too).
    std::string out = map.preamble;
    out += map.preamble.empty() ? "" : "\n";
    out += "[map]\nname = " + quote(map.name) + "\nseed = " + std::to_string(map.seed)
           + "\nwidth = " + std::to_string(map.width) + "\nheight = " + std::to_string(map.height)
           + "\nclimate = \"" + std::string{game::climate_name(map.climate)} + "\"\n";
    // G50: written only when it says something, so a map that never had a time of day is saved as
    // the bytes it was loaded from (the same rule as `pools` and a scenery's `turned`).
    out += map.time_of_day == game::TimeOfDay::Noon
               ? ""
               : "time_of_day = \"" + std::string{game::time_of_day_name(map.time_of_day)} + "\"\n";
    out += map.day_length_minutes == 0
               ? ""
               : "day_length_minutes = " + std::to_string(map.day_length_minutes) + "\n";
    out += map.no_pools ? "pools = \"none\"\n" : "";
    std::vector<std::string> rows;
    for (int y = 0; y < map.height; ++y) {
        std::string row;
        for (int x = 0; x < map.width; ++x) {
            row += terrain_letter(map.terrain[map.index(x, y)]);
        }
        rows.push_back(row);
    }
    out += "\n[terrain]\n";
    append_rows(out, rows);
    rows.clear();
    for (int y = 0; y < map.height; ++y) {
        std::string row;
        for (int x = 0; x < map.width; ++x) {
            const std::string cell = std::to_string(map.heights[map.index(x, y)]);
            row += x == 0 ? "" : " ";
            row += std::string(cell.size() < 4 ? 4 - cell.size() : 0, ' ') + cell;
        }
        rows.push_back(row);
    }
    out += "\n[height]\n";
    append_rows(out, rows);
    rows.clear();
    for (int y = 0; y < map.height; ++y) {
        std::string row;
        for (int x = 0; x < map.width; ++x) {
            row += map.solid[map.index(x, y)] != 0 ? '#' : '.';
        }
        rows.push_back(row);
    }
    out += "\n[solid]\n";
    append_rows(out, rows);
    for (const MapSpawn& spawn : map.spawns) {
        out += "\n[[spawn]]\nside = " + quote(spawn.side) + "\nx = " + std::to_string(spawn.x)
               + "\ny = " + std::to_string(spawn.y) + "\n";
    }
    for (const MapPlace& place : map.places) {
        out += "\n[[place]]\nname = " + quote(place.name) + "\nx = " + std::to_string(place.x)
               + "\ny = " + std::to_string(place.y) + "\nw = " + std::to_string(place.w)
               + "\nh = " + std::to_string(place.h) + "\n";
    }
    for (const MapVolume& v : map.volumes) {
        out += "\n[[volume]]\nx = " + std::to_string(v.x) + "\ny = " + std::to_string(v.y)
               + "\nturned = " + (v.turned ? "true" : "false")
               + "\nbase = " + std::to_string(v.base) + "\ntop = " + std::to_string(v.top) + "\n";
        rows.clear();
        // A digit mask is written in digits, an open tile as '.', except that a digit mask with
        // no solid tile at all writes its first as '0', so it reads back as a digit mask.
        bool first_open = v.mask_bits == 0;
        for (int ly = 0; ly < v.mask_height; ++ly) {
            std::string row;
            for (int lx = 0; lx < v.mask_width; ++lx) {
                const auto bit = static_cast<unsigned>(ly * v.mask_width + lx);
                if (v.levels.empty()) {
                    row += ((v.mask_bits >> bit) & 1U) != 0 ? '#' : '.';
                    continue;
                }
                const int level = v.levels.at(bit);
                row += level > 0 ? static_cast<char>('0' + level) : first_open ? '0' : '.';
                first_open = false;
            }
            rows.push_back(row);
        }
        out += "mask = \"\"\"\n";
        for (const std::string& row : rows) {
            out += row + "\n";
        }
        out += "\"\"\"\n";
    }
    // POOLS LAST (G20), so a pool a person appends to the end of a file is already canonical.
    for (const sim::Pool& pool : map.pools) {
        out += "\n[[pool]]\nx = " + std::to_string(pool.tile_x)
               + "\ny = " + std::to_string(pool.tile_y) + "\n";
    }
    // SCENERY AFTER THE POOLS (G49a): drawn and nothing else, so it goes where a hand-added table
    // lands. Defaults (turned 0, blocking none) are not written.
    for (const MapScenery& plant : map.scenery) {
        out += "\n[[scenery]]\nkind = " + quote(std::string{game::scenery_kind_name(plant.kind)})
               + "\nx = " + std::to_string(plant.x) + "\ny = " + std::to_string(plant.y) + "\n";
        if (plant.turned != 0) {
            out += "turned = " + std::to_string(plant.turned) + "\n";
        }
        if (plant.blocking != 0U) {
            out += "blocking = " + quote(game::scenery_blocking_text(plant.blocking)) + "\n";
        }
    }
    return out;
}

MapParse parse_map(std::string_view text) {
    std::vector<Section> sections;
    Failure failure;
    Remarks remarks;
    if (!read_sections(text, sections, remarks, failure)) {
        return fail(failure);
    }
    MapParse result;
    MapDoc& map = result.map;
    map.preamble = std::move(remarks.preamble);
    result.lost_comment_line = remarks.lost_comment_line;
    const Section* header = nullptr;
    const Section* terrain = nullptr;
    const Section* heights = nullptr;
    const Section* solid = nullptr;
    for (const Section& section : sections) {
        const Section** slot = section.name == "map"       ? &header
                               : section.name == "terrain" ? &terrain
                               : section.name == "height"  ? &heights
                               : section.name == "solid"   ? &solid
                                                           : nullptr;
        if (section.name == "spawn" || section.name == "place" || section.name == "volume"
            || section.name == "pool" || section.name == "scenery") {
            if (!section.array) {
                return fail({section.line, "[[" + section.name + "]] is a repeated table"});
            }
            continue;
        }
        if (slot == nullptr) {
            return fail({section.line, "unknown table '" + section.name + "'"});
        }
        if (section.array || *slot != nullptr) {
            return fail({section.line, "[" + section.name + "] is one table, written once"});
        }
        *slot = &section;
    }
    if (header == nullptr || terrain == nullptr || heights == nullptr) {
        return fail({0, "a map needs [map], [terrain] and [height]"});
    }
    {
        Fields f{*header, failure};
        if (!f.string("name", map.name) || !f.integer("width", map.width, kMapMinSide, kMapMaxSide)
            || !f.integer("height", map.height, kMapMinSide, kMapMaxSide)) {
            return fail(failure);
        }
        const Entry* seed_entry = f.find("seed");
        if (seed_entry == nullptr) {
            return fail(failure);
        }
        std::uint64_t parsed_seed = 0;
        if (!parse_number(seed_entry->text, parsed_seed)) {
            return fail({seed_entry->line, "'seed' wants an unsigned integer"});
        }
        map.seed = parsed_seed;
        if (!f.climate(map.climate) || !f.time_of_day(map.time_of_day)
            || !f.day_length(map.day_length_minutes) || !f.pools_none(map.no_pools)) {
            return fail(failure);
        }
        if (!f.nothing_left()) {
            return fail(failure);
        }
    }
    const auto cells = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);
    map.terrain.assign(cells, Terrain::Flat);
    map.heights.assign(cells, 0);
    map.solid.assign(cells, 0);
    const auto raster = [&](const Section& section, auto reader) {
        Fields f{section, failure};
        const std::vector<std::string>* rows = f.rows();
        return rows != nullptr && f.nothing_left()
               && reader(*rows, f.line_of("rows"), map, failure);
    };
    if (!raster(*terrain, read_terrain) || !raster(*heights, read_heights)
        || (solid != nullptr && !raster(*solid, read_solid))) {
        return fail(failure);
    }
    for (const Section& section : sections) {
        Fields f{section, failure};
        if (section.name == "spawn") {
            MapSpawn spawn;
            if (!f.string("side", spawn.side) || !f.integer("x", spawn.x, 0, map.width - 1)
                || !f.integer("y", spawn.y, 0, map.height - 1) || !f.nothing_left()) {
                return fail(failure);
            }
            if (spawn.side != "player" && spawn.side != "enemy") {
                return fail({f.line_of("side"), "'side' is \"player\" or \"enemy\""});
            }
            map.spawns.push_back(spawn);
        } else if (section.name == "place") {
            MapPlace place;
            if (!f.string("name", place.name) || !f.integer("x", place.x, 0, map.width - 1)
                || !f.integer("y", place.y, 0, map.height - 1)
                || !f.integer("w", place.w, 1, map.width) || !f.integer("h", place.h, 1, map.height)
                || !f.nothing_left()) {
                return fail(failure);
            }
            if (place.x + place.w > map.width || place.y + place.h > map.height) {
                return fail({section.line, "a place runs off the map"});
            }
            map.places.push_back(place);
        } else if (section.name == "volume") {
            MapVolume volume;
            if (!read_volume(f, map, volume, failure) || !f.nothing_left()) {
                return fail(failure);
            }
            map.volumes.push_back(volume);
        } else if (section.name == "pool") {
            sim::Pool pool;
            if (map.no_pools) {
                return fail({section.line, "[[pool]] contradicts pools = \"none\" in [map]"});
            }
            if (!f.integer("x", pool.tile_x, 0, map.width - 1)
                || !f.integer("y", pool.tile_y, 0, map.height - 1) || !f.nothing_left()) {
                return fail(failure);
            }
            const std::string tile
                = "(" + std::to_string(pool.tile_x) + ", " + std::to_string(pool.tile_y) + ")";
            // ONE TILE, ONE POOL: the sim finds a pool by its tile (`pool_at`), so a second one
            // there would be a pool no scavenger could ever be told apart from the first.
            if (std::find(map.pools.begin(), map.pools.end(), pool) != map.pools.end()) {
                return fail({section.line, "a pool is already on tile " + tile});
            }
            if (map.solid[map.index(pool.tile_x, pool.tile_y)] != 0) {
                return fail(
                    {section.line, "a pool on a [solid] tile " + tile + " can never be reached"});
            }
            map.pools.push_back(pool);
        } else if (section.name == "scenery") {
            if (!read_scenery(f, map, map.scenery.emplace_back(), failure)) {
                return fail(failure);
            }
        }
    }
    result.ok = true;
    return result;
}

MapParse load_map_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        MapParse parsed;
        parsed.error = "cannot read " + path.string();
        return parsed;
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parse_map(text);
}

MapSave save_map_text(const MapParse& parsed) {
    MapSave saved;
    if (!parsed.ok) {
        saved.error = parsed.error;
        return saved;
    }
    if (parsed.lost_comment_line > 0) {
        saved.error = "line " + std::to_string(parsed.lost_comment_line)
                      + ": a comment after [map] would be lost by a save (move it into the "
                        "comment at the top of the file)";
        return saved;
    }
    std::string text = write_map(parsed.map);
    const MapParse back = parse_map(text);
    if (!back.ok || back.map != parsed.map) {
        saved.error = "the written map does not read back as the map that was loaded"
                      + (back.ok ? std::string{} : " (" + back.error + ")");
        return saved;
    }
    saved.text = std::move(text);
    saved.ok = true;
    return saved;
}

MapSave save_map_file(const MapParse& parsed, const std::filesystem::path& path) {
    MapSave saved = save_map_text(parsed);
    if (!saved.ok) {
        return saved;
    }
    const std::filesystem::path temp = path.string() + ".saving";
    const auto refuse = [&] {
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        saved.ok = false;
        saved.error = "cannot write " + path.string();
        return saved;
    };
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        file << saved.text;
        if (!file.flush()) {
            return refuse();
        }
    }
    std::error_code error;
    std::filesystem::rename(temp, path, error);
    if (error) {
        return refuse();
    }
    return saved;
}

world::MapGround map_ground(const MapDoc& map) {
    world::MapGround ground;
    ground.width = map.width;
    ground.height = map.height;
    ground.solid = map.solid;
    ground.tiles.reserve(map.heights.size());
    for (std::size_t i = 0; i < map.heights.size(); ++i) {
        ground.tiles.push_back(
            world::Tile{static_cast<std::int16_t>(map.heights[i]), map.terrain[i]});
    }
    return ground;
}

std::array<std::optional<sim::BaseTile>, 2> map_bases(const MapDoc& map) {
    std::array<std::optional<sim::BaseTile>, 2> bases;
    for (const MapSpawn& spawn : map.spawns) {
        std::optional<sim::BaseTile>& slot = bases.at(spawn.side == "player" ? 0 : 1);
        if (!slot.has_value()) {
            slot = sim::BaseTile{spawn.x, spawn.y};
        }
    }
    return bases;
}

sim::ScenarioData map_scenario_data(const MapDoc& map, sim::ScenarioData base) {
    const std::array<std::optional<sim::BaseTile>, 2> bases = map_bases(map);
    for (std::size_t side = 0; side < 2; ++side) {
        std::optional<sim::BaseTile>& slot = side == 0 ? base.player_base : base.enemy_base;
        if (!slot.has_value()) {
            slot = bases.at(side);
        }
    }
    base.volumes = placed_volumes(map);
    if (map.no_pools) {
        base.no_pools = true; // the map SAYS none: the seed lays none (G29)
    } else if (!map.pools.empty()) {
        base.pools = map.pools; // the map's own; a map that says nothing keeps the seed's lay
    }
    return base;
}

std::vector<game::SceneryPlant> scenery_plants(const MapDoc& map) {
    std::vector<game::SceneryPlant> plants;
    plants.reserve(map.scenery.size());
    for (const MapScenery& s : map.scenery) {
        plants.push_back({s.kind, s.x, s.y, s.turned});
    }
    return plants;
}

std::vector<sim::PlacedVolume> placed_volumes(const MapDoc& map) {
    std::vector<sim::PlacedVolume> out;
    for (const MapVolume& v : map.volumes) {
        sim::PlacedVolume placed;
        placed.x = v.x;
        placed.y = v.y;
        placed.turned = v.turned;
        placed.volume.base = sim::Fixed::from_raw(v.base * sim::Fixed::kOne);
        if (v.levels.empty()) {
            // The old form, exactly as before G15: one volume, every solid tile the whole height.
            placed.volume.extent = sim::SolidMask{v.mask_width, v.mask_height, v.mask_bits};
            placed.volume.top = sim::Fixed::from_raw(v.top * sim::Fixed::kOne);
            out.push_back(placed);
            continue;
        }
        // A DIGIT MASK is laid down as one volume per digit it uses, lowest first: the tiles of
        // that digit, from the base to `digit_top`. Every tile is in at most one of them, so the
        // sim -- which already reads any number of volumes -- needs nothing new.
        for (int level = 1; level <= kMaskFullLevel; ++level) {
            std::uint64_t bits = 0;
            for (std::size_t i = 0; i < v.levels.size(); ++i) {
                if (v.levels[i] == level) {
                    bits |= std::uint64_t{1} << i;
                }
            }
            if (bits == 0) {
                continue;
            }
            placed.volume.extent = sim::SolidMask{v.mask_width, v.mask_height, bits};
            placed.volume.top = digit_top(v.base, v.top, level);
            out.push_back(placed);
        }
    }
    return out;
}

} // namespace protekt::app
