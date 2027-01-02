// protekt-launcher (G191): a window that COMPOSES a protekt-game command line, shows it, and runs
// it. The flags are the contract and this is a way in: it invents no switch, it always shows the
// line it is about to run, and it writes nothing to the disk -- it starts the same every time.
//
// SDL3 only, and no protekt library: a device picker that needs a working Vulkan is useless exactly
// when Vulkan is what is broken. So what it knows of missions and devices it learns by RUNNING the
// two binaries beside it -- `protekt-map missions DIR`, `protekt-game --gpu list`,
// `protekt-game --options` (G197: the OPTIONS list IS that table), the lists it names, such as
// `protekt-game --list-times`, and, for the V key, `protekt-game --gpu check` -- and reading what
// they say. Each is a `Question` (G194): it has two seconds, and the window draws on meanwhile.
// `--print`, `--list-missions` and `--list-gpus` are the same answers as plain text, with no
// window. The gate tests both halves (tests/test_launcher.cpp).
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "protekt/app/args.hpp"
#include "protekt/app/cli_schema.hpp"
#include "protekt/app/help.hpp"
#include "protekt/app/mission_text.hpp"
#include "protekt/rng.hpp"
#include "protekt/version.hpp"

namespace {

namespace fs = std::filesystem;
namespace cli = protekt::app::cli;
using protekt::app::HelpPage;
using protekt::app::OptionSpec;
using protekt::app::plain;
using protekt::app::quoted_value;

// ================================ the command line ================================

/// A flag of the game and its value, which is empty when it takes none.
struct Word {
    std::string flag{};
    std::string value{};
};

/// Everything the launcher can say. Nothing chosen adds no word to the line.
struct Choice {
    std::vector<Word> words{}; ///< in the order of the line, each flag once
    std::string icd{}; ///< the driver manifest to pin, for a device `--gpu` alone cannot reach
    bool x11 = false;

    void set(std::string_view flag, const std::string& value) {
        std::erase_if(words, [flag](const Word& word) { return word.flag == flag; });
        words.push_back({std::string{flag}, value});
    }
    [[nodiscard]] const Word* find(std::string_view flag) const {
        const auto found = std::ranges::find(words, flag, &Word::flag);
        return found == words.end() ? nullptr : &*found;
    }
    /// What `flag` was given; empty when it was not.
    [[nodiscard]] std::string value(std::string_view flag) const {
        const Word* word = find(flag);
        return word == nullptr ? std::string{} : word->value;
    }
};

/// A command as it is run, and (`line`) as it is typed.
struct Command {
    std::vector<std::pair<std::string, std::string>> environment{};
    std::vector<std::string> words{};
};

Command compose(const std::string& game, const Choice& choice) {
    Command command;
    if (!choice.icd.empty()) {
        command.environment.emplace_back("VK_ICD_FILENAMES", choice.icd);
    }
    if (choice.x11) {
        command.environment.emplace_back("SDL_VIDEO_DRIVER", "x11");
    }
    command.words.push_back(game);
    for (const Word& word : choice.words) {
        command.words.push_back(word.flag);
        if (!word.value.empty()) {
            command.words.push_back(word.value);
        }
    }
    return command;
}

/// `text` as one shell word: bare when it is an ordinary one, else in double quotes, else (a `!`,
/// which an interactive shell expands inside them) in single ones.
std::string shell_word(std::string_view text) {
    const bool plain = !text.empty() && std::ranges::all_of(text, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0
               || std::string_view{"/._-+:,@%"}.find(c) != std::string_view::npos;
    });
    if (plain) {
        return std::string{text};
    }
    const bool single = text.find('!') != std::string_view::npos;
    std::string out{single ? '\'' : '"'};
    for (const char c : text) {
        if (single && c == '\'') {
            out += "'\\'";
        } else if (!single && std::string_view{"\"\\$`"}.find(c) != std::string_view::npos) {
            out += '\\';
        }
        out += c;
    }
    out += single ? '\'' : '"';
    return out;
}

/// The three parts of the typed line, apart because the window draws them apart.
struct Line {
    std::string environment{}; ///< `NAME=value `, a space after each
    std::string program{};
    std::string arguments{}; ///< a space before each
    [[nodiscard]] std::string whole() const { return environment + program + arguments; }
};

Line line_of(const Command& command) {
    Line line;
    for (const auto& [name, value] : command.environment) {
        line.environment += name + "=" + shell_word(value) + " ";
    }
    line.program = shell_word(command.words.front());
    for (const std::string& word : std::span{command.words}.subspan(1)) {
        line.arguments += " " + shell_word(word);
    }
    return line;
}

// ================================ where things are ================================

/// The directory this executable is in.
fs::path beside() {
    const char* base = SDL_GetBasePath();
    return fs::path{base == nullptr ? "." : base};
}

/// `path` as a person here would type it: from the working directory when it is under it (with a
/// slash in it, so that a shell runs it as a file), else in full.
std::string near(const fs::path& path) {
    std::error_code ignored;
    const fs::path here = fs::current_path(ignored);
    const fs::path relative = path.lexically_relative(here);
    if (relative.empty() || *relative.begin() == "..") {
        return path.string();
    }
    return relative.has_parent_path() ? relative.string() : "./" + relative.string();
}

std::string game_program() { return near(beside() / "protekt-game"); }

// ================================ running a program ================================

/// Calls an SDL function that ends an object, for `std::unique_ptr`.
template <auto End> struct Ender {
    template <typename T> void operator()(T* object) const { End(object); }
};
using ProcessPtr = std::unique_ptr<SDL_Process, Ender<SDL_DestroyProcess>>;
using EnvironmentPtr = std::unique_ptr<SDL_Environment, Ender<SDL_DestroyEnvironment>>;
using WindowPtr = std::unique_ptr<SDL_Window, Ender<SDL_DestroyWindow>>;
using RendererPtr = std::unique_ptr<SDL_Renderer, Ender<SDL_DestroyRenderer>>;
using TexturePtr = std::unique_ptr<SDL_Texture, Ender<SDL_DestroyTexture>>;

/// Starts `command` with nothing on its stdin and its stderr on a pipe; its stdout is a pipe too
/// when `hear_stdout`, else ours. Null, with SDL's reason in `why`, when it does not start.
ProcessPtr start(const Command& command, bool hear_stdout, std::string& why) {
    std::vector<const char*> words;
    words.reserve(command.words.size() + 1);
    for (const std::string& word : command.words) {
        words.push_back(word.c_str());
    }
    words.push_back(nullptr);
    const EnvironmentPtr environment{SDL_CreateEnvironment(true)};
    for (const auto& [name, value] : command.environment) {
        SDL_SetEnvironmentVariable(environment.get(), name.c_str(), value.c_str(), true);
    }
    const SDL_PropertiesID how = SDL_CreateProperties();
    SDL_SetPointerProperty(how, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           static_cast<void*>(words.data()));
    SDL_SetPointerProperty(how, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment.get());
    SDL_SetNumberProperty(how, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(how, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,
                          hear_stdout ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_INHERITED);
    SDL_SetNumberProperty(how, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_APP);
    ProcessPtr process{SDL_CreateProcessWithProperties(how)};
    if (process == nullptr) {
        why = "cannot run " + command.words.front() + ": " + SDL_GetError();
    }
    SDL_DestroyProperties(how);
    return process;
}

/// What is waiting on one of a process's pipes; empty when nothing is. Never blocks.
std::string waiting_on(SDL_Process* process, const char* pipe) {
    std::string text;
    auto* stream = static_cast<SDL_IOStream*>(
        SDL_GetPointerProperty(SDL_GetProcessProperties(process), pipe, nullptr));
    if (stream == nullptr) {
        return text;
    }
    std::array<char, 4096> buffer{};
    while (const std::size_t got = SDL_ReadIO(stream, buffer.data(), buffer.size())) {
        text.append(buffer.data(), got);
    }
    return text;
}

struct Answer {
    int code = -1;
    std::string out{};
    std::string err{};
    std::string failure{}; ///< why there is no answer at all: it did not start, or did not end
};

/// How long a program is waited for (G194). Longer under a sanitizer, whose programs take ten times
/// as long to say the same.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr std::uint64_t kPatienceMs = 4'000;
#else
constexpr std::uint64_t kPatienceMs = 2'000;
#endif

/// A program that was asked something. `poll` never waits for it; one that has not ended in
/// `kPatienceMs` is stopped, for a driver that hangs must not take the launcher with it.
class Question {
public:
    explicit Question(const Command& command)
        : program_{command.words.front()}, process_{start(command, true, answer_.failure)} {}
    Question(const Question&) = delete;
    Question& operator=(const Question&) = delete;
    Question(Question&&) = delete;
    Question& operator=(Question&&) = delete;
    ~Question() { stop(); }

    /// The answer, once there is one or there will be none.
    const Answer* poll() {
        if (process_ == nullptr) {
            return &answer_;
        }
        const bool over = SDL_WaitProcess(process_.get(), false, &answer_.code);
        // After asking, so that nothing it said last is missed.
        answer_.out += waiting_on(process_.get(), SDL_PROP_PROCESS_STDOUT_POINTER);
        answer_.err += waiting_on(process_.get(), SDL_PROP_PROCESS_STDERR_POINTER);
        if (over) {
            process_.reset();
            return &answer_;
        }
        if (SDL_GetTicks() - since_ > kPatienceMs) {
            stop();
            answer_.failure = program_ + " did not answer in " + std::to_string(kPatienceMs / 1000)
                              + " seconds";
            return &answer_;
        }
        return nullptr;
    }

private:
    /// Does not wait for the end: a process stuck in a driver may not die even of this.
    void stop() {
        if (process_ != nullptr) {
            SDL_KillProcess(process_.get(), true);
            process_.reset();
        }
    }

    std::string program_;
    Answer answer_{};
    ProcessPtr process_;
    std::uint64_t since_ = SDL_GetTicks();
};

/// Polls until there is an answer, for the modes that have nothing else to do.
Answer ask(const Command& command) {
    Question question{command};
    for (;;) {
        if (const Answer* answer = question.poll(); answer != nullptr) {
            return *answer;
        }
        SDL_Delay(1);
    }
}

std::string first_line(const std::string& text) { return text.substr(0, text.find('\n')); }

// ================================ missions ================================

struct Mission {
    std::string path{}; ///< what `--scenario` is given
    std::string text{}; ///< `about`, then `lesson`
    bool watchable = false;
    std::string complaint{}; ///< why the game refuses it; empty when it does not
};

struct Missions {
    std::vector<Mission> list{};
    std::string failure{}; ///< why protekt-map could not be asked, when it could not
};

/// The mission's prose from its own file, else what the listing said of it.
std::string mission_text(const fs::path& directory, std::string_view listed) {
    std::ifstream file(directory / "mission.toml");
    const protekt::app::MissionText text = protekt::app::read_mission_text(file);
    const std::string both
        = text.about + (text.about.empty() || text.lesson.empty() ? "" : " ") + text.lesson;
    return both.empty() ? plain(listed) : both;
}

Command missions_question(const fs::path& folder) {
    return {{}, {near(beside() / "protekt-map"), "missions", near(folder)}};
}

/// The missions of `folder`, by name, as `protekt-map missions` has them: a row of its stdout,
/// `NAME  ABOUT  watchable`, is one the game can play, and a line of its stderr,
/// `protekt-map: FOLDER/NAME: WHY`, one that it refuses.
Missions read_missions(const fs::path& folder, const Answer& answer) {
    constexpr std::string_view kGap = "  ";
    Missions found;
    if (!answer.failure.empty()) {
        found.failure = answer.failure;
        return found;
    }
    std::istringstream rows(answer.out);
    std::string line;
    while (std::getline(rows, line)) {
        const std::size_t name = line.find(kGap);
        const std::size_t last = line.rfind(kGap);
        if (name == std::string::npos || last <= name) {
            continue;
        }
        const fs::path directory = folder / line.substr(0, name);
        found.list.push_back(
            {near(directory),
             mission_text(directory, std::string_view{line}.substr(name + 2, last - name - 2)),
             line.substr(last + kGap.size()) == "watchable",
             {}});
    }
    const std::string prefix
        = "protekt-map: " + (fs::path{near(folder)}.lexically_normal() / "").string();
    std::istringstream refusals(answer.err);
    while (std::getline(refusals, line)) {
        const std::size_t colon = line.find(": ", std::min(prefix.size(), line.size()));
        if (line.starts_with(prefix) && colon != std::string::npos) {
            const fs::path directory = folder / line.substr(prefix.size(), colon - prefix.size());
            found.list.push_back(
                {near(directory), mission_text(directory, ""), false, plain(line)});
        }
    }
    if (found.list.empty() && answer.code != 0 && answer.code != 1) { // 1: there are none
        found.failure = "protekt-map missions: exit " + std::to_string(answer.code) + ": "
                        + plain(first_line(answer.err));
    }
    std::ranges::sort(found.list, {}, &Mission::path);
    return found;
}

/// Asks for the missions of the working directory, and for those next to the executable when it has
/// none.
class MissionSearch {
public:
    /// What there is, once it is known.
    std::optional<Missions> poll() {
        std::error_code ignored;
        while (at_ < folders_.size()) {
            const fs::path& folder = folders_.at(at_);
            if (!question_.has_value()) {
                if (!fs::is_directory(folder, ignored)) {
                    ++at_;
                    continue;
                }
                question_.emplace(missions_question(folder));
            }
            const Answer* answer = question_->poll();
            if (answer == nullptr) {
                return {};
            }
            Missions found = read_missions(folder, *answer);
            question_.reset();
            ++at_;
            if (!found.list.empty() || !found.failure.empty()) {
                return found;
            }
        }
        return Missions{};
    }

private:
    static fs::path here() {
        std::error_code ignored;
        return fs::current_path(ignored);
    }

    std::array<fs::path, 2> folders_{here() / "missions", beside() / "missions"};
    std::size_t at_ = 0;
    std::optional<Question> question_{};
};

Missions find_missions() {
    MissionSearch search;
    for (;;) {
        if (std::optional<Missions> found = search.poll(); found.has_value()) {
            return *std::move(found);
        }
        SDL_Delay(1);
    }
}

std::string no_missions(const Missions& missions) {
    return missions.failure.empty()
               ? "no mission in missions/ of the working directory or next to the executable ("
                     + beside().string() + ")"
               : "the missions are not known: " + missions.failure;
}

std::string_view verdict_text(const Mission& mission) {
    if (!mission.complaint.empty()) {
        return "REFUSED";
    }
    return mission.watchable ? "checks clean, watchable" : "checks clean, not watchable";
}

// ================================ the game's table ================================

/// What a listing of the game says: `--list-times`, or any that a row of the table names.
struct Listing {
    std::vector<Word> lines{}; ///< `FLAG VALUE` each, as it would be typed
    std::string failure{};     ///< why the game could not be asked, when it could not

    [[nodiscard]] std::vector<std::string> values_of(std::string_view flag) const {
        std::vector<std::string> values;
        for (const Word& line : lines) {
            if (line.flag == flag) {
                values.push_back(line.value);
            }
        }
        return values;
    }
};

constexpr std::string_view kListTimes = "--list-times";

Command listing_question(const std::string& source) {
    Command command{{}, {game_program()}};
    std::istringstream in(source);
    for (std::string word; in >> word;) {
        command.words.push_back(word);
    }
    return command;
}

Listing read_listing(const std::string& source, const Answer& answer) {
    Listing listing;
    std::istringstream in(answer.out);
    for (std::string line; std::getline(in, line);) {
        const std::size_t space = line.find(' ');
        if (line.starts_with("--") && space != std::string::npos) {
            listing.lines.push_back({line.substr(0, space), line.substr(space + 1)});
        }
    }
    if (!answer.failure.empty()) {
        listing.failure = answer.failure;
    } else if (answer.code != 0 || listing.lines.empty()) {
        listing.failure = game_program() + " " + source + ": exit " + std::to_string(answer.code)
                          + ", and no list";
    }
    return listing;
}

/// Whole numbers from `least` to `most`, which a listing writes `1..1440`.
struct Bounds {
    int least = 0;
    int most = 0;
};

std::optional<Bounds> bounds_of(const std::vector<std::string>& values) {
    constexpr std::string_view kTo = "..";
    if (values.size() != 1) {
        return {};
    }
    const std::string_view text{values.front()};
    const std::size_t to = text.find(kTo);
    Bounds bounds;
    if (to == std::string_view::npos
        || !protekt::app::parse_number(text.substr(0, to), bounds.least)
        || !protekt::app::parse_number(text.substr(to + kTo.size()), bounds.most)
        || bounds.most < bounds.least) {
        return {};
    }
    return bounds;
}

/// Why the game would refuse the light that is chosen; empty when it would not.
std::string light_refusal(const Choice& choice, const Listing& times) {
    const std::string time = choice.value("--time-of-day");
    const std::vector<std::string> names = times.values_of("--time-of-day");
    if (!time.empty() && std::ranges::find(names, time) == names.end()) {
        std::string all;
        for (const std::string& name : names) {
            all += (all.empty() ? "" : ", ") + name;
        }
        return "--time-of-day wants one of " + all + ", got '" + time + "'";
    }
    const std::string day = choice.value("--day-length");
    const Bounds bounds = bounds_of(times.values_of("--day-length")).value_or(Bounds{});
    int minutes = 0;
    if (!day.empty()
        && (!protekt::app::parse_number(day, minutes) || minutes < bounds.least
            || minutes > bounds.most)) {
        return "--day-length wants whole minutes from " + std::to_string(bounds.least) + " to "
               + std::to_string(bounds.most) + ", got '" + day + "'";
    }
    return {};
}

/// A row of `protekt-game --options`, which is a `cli::Row` in text.
struct TableRow {
    std::string name{};
    bool takes_value = false;
    std::vector<std::string> values{};
    std::string values_from{};
    std::string group{};
    std::string fallback{};
};

struct Table {
    std::vector<TableRow> rows{};
    std::map<std::string, cli::Kind> groups{}; ///< the rule of each group of rows
    std::string failure{};                     ///< why there is no table, when there is none
};

Command table_question() { return {{}, {game_program(), "--options"}}; }

std::vector<std::string> split(const std::string& text, char between) {
    std::vector<std::string> parts;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, between);) {
        parts.push_back(part);
    }
    return parts;
}

/// Takes one line of the table. Returns what is wrong with it, or nothing.
std::string read_table_line(const std::string& line, Table& table) {
    constexpr std::string_view kFrom = "from ";
    constexpr std::size_t kRowFields = 6;
    constexpr std::size_t kRuleFields = 4;
    std::vector<std::string> fields = split(line, '\t');
    if (!line.starts_with("--")) {
        const std::optional<cli::Kind> kind = cli::kind_named(fields.front());
        if (!kind.has_value()) {
            return "'" + fields.front() + "' is no kind of rule";
        }
        if (fields.size() != kRuleFields) {
            return "a rule has " + std::to_string(kRuleFields) + " fields";
        }
        if (cli::is_group(*kind)) {
            table.groups[fields.at(1)] = *kind;
        }
        return {};
    }
    if (fields.size() != kRowFields) {
        return fields.front() + " has not " + std::to_string(kRowFields) + " fields";
    }
    for (std::string& field : fields) {
        field = field == "-" ? "" : field;
    }
    TableRow row{.name = fields.at(0),
                 .takes_value = fields.at(1) == "yes",
                 .group = fields.at(3),
                 .fallback = fields.at(4)};
    if (fields.at(2).starts_with(kFrom)) {
        row.values_from = fields.at(2).substr(kFrom.size());
    } else {
        row.values = split(fields.at(2), ',');
    }
    if (!row.group.empty() && (row.takes_value || row.values.size() != 1)) {
        return row.name + " is in a group, and takes a value: no row here shows that";
    }
    table.rows.push_back(std::move(row));
    return {};
}

Table read_table(const Answer& answer) {
    const std::string asked = game_program() + " --options: ";
    Table table;
    if (!answer.failure.empty()) {
        table.failure = answer.failure;
        return table;
    }
    std::istringstream in(answer.out);
    std::string wrong;
    for (std::string line; wrong.empty() && std::getline(in, line);) {
        if (!line.empty()) {
            wrong = read_table_line(line, table);
        }
    }
    for (const TableRow& row : table.rows) {
        if (wrong.empty() && !row.group.empty() && !table.groups.contains(row.group)) {
            wrong = "'" + row.group + "' has no rule";
        }
    }
    if (answer.code != 0 || (wrong.empty() && table.rows.empty())) {
        wrong = "exit " + std::to_string(answer.code) + ", and no table";
    }
    if (!wrong.empty()) {
        table = Table{.failure = asked + wrong};
    }
    return table;
}

// ================================ devices ================================

struct Device {
    std::string name{};
    std::string about{}; ///< `driver NVIDIA, discrete, nvidia_icd.json`, or why it is unreadable
    std::string icd{};   ///< the manifest to pin, when `--gpu` alone would get another device
    bool readable = true;
    bool reachable = false; ///< the listing gave a line that picks it
    bool picked = false;    ///< what a run with no `--gpu` gets
    bool nvidia = false;    ///< NVIDIA's own driver (Mesa's NVK on the same card is not)
};

struct Devices {
    int code = 0;
    std::vector<Device> list{};
    std::string complaint{}; ///< why there are none
};

/// Takes one indented line of the listing for the device it stands under.
void read_paste_line(std::string_view line, Device& device) {
    constexpr std::string_view kPin = "VK_ICD_FILENAMES=";
    if (line.starts_with("--gpu ")) {
        device.reachable = true;
    } else if (line.starts_with(kPin) && !device.reachable) {
        const std::string_view rest = line.substr(kPin.size());
        device.icd = rest.starts_with('"') ? quoted_value(rest)
                                           : std::string{rest.substr(0, rest.find(' '))};
        device.reachable = true;
    }
}

/// Reads what `protekt-game --gpu list` prints (`render::report_gpus`): `* NAME  [driver D, ...]`
/// with its paste lines indented under it, and `  UNREADABLE  [FILE: why]`.
std::vector<Device> read_device_list(const std::string& text) {
    constexpr std::string_view kIndent = "      ";
    constexpr std::string_view kDriver = "  [driver ";
    constexpr std::string_view kUnreadable = "  UNREADABLE  [";
    constexpr std::size_t kMark = 2; // `* ` or two spaces
    std::vector<Device> found;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t driver = line.rfind(kDriver);
        if (line.starts_with(kIndent)) {
            if (!found.empty()) {
                read_paste_line(std::string_view{line}.substr(kIndent.size()), found.back());
            }
        } else if (line.starts_with(kUnreadable)) {
            Device device;
            device.name = "UNREADABLE";
            device.about
                = plain(line.substr(kUnreadable.size(), line.rfind(']') - kUnreadable.size()));
            device.readable = false;
            found.push_back(std::move(device));
        } else if (driver != std::string::npos && driver > kMark) {
            Device device;
            device.name = line.substr(kMark, driver - kMark);
            device.about = plain(line.substr(driver + 3, line.rfind(']') - driver - 3));
            device.picked = line.starts_with('*');
            device.nvidia = device.about.starts_with("driver NVIDIA,")
                            || device.about.find("nvidia_icd") != std::string::npos;
            found.push_back(std::move(device));
        }
    }
    return found;
}

Command devices_question() { return {{}, {game_program(), "--gpu", "list"}}; }

Devices read_devices(const Answer& answer) {
    Devices devices;
    devices.code = answer.failure.empty() ? answer.code : 1;
    devices.list = read_device_list(answer.out);
    if (!answer.failure.empty()) {
        devices.complaint = answer.failure;
    } else if (answer.code != 0 || devices.list.empty()) {
        devices.complaint = answer.err.empty()
                                ? game_program() + " --gpu list: exit "
                                      + std::to_string(answer.code) + ", and no device"
                                : answer.err.substr(0, answer.err.find_last_not_of('\n') + 1);
    }
    return devices;
}

/// A device's part of the choice.
void choose(Choice& choice, const Device& device) {
    choice.set("--gpu", device.name);
    choice.icd = device.icd;
}

/// Asks whether a window can be opened on the device this choice gets, in the environment the game
/// would get: the driver that is pinned, and the client that is chosen.
Command check_question(const std::string& game, const Choice& choice) {
    Choice device_only;
    device_only.icd = choice.icd;
    device_only.x11 = choice.x11;
    Command command = compose(game, device_only);
    command.words = {game, "--gpu", "check"};
    if (const std::string gpu = choice.value("--gpu"); !gpu.empty()) {
        command.words.push_back(gpu);
    }
    return command;
}

/// What the check said, in lines: the game's own words, and which key its advice is in here.
std::vector<std::string> check_words(const Answer& answer) {
    if (!answer.failure.empty()) {
        return {plain("no answer: " + answer.failure + ". V asks again.")};
    }
    std::vector<std::string> lines;
    std::istringstream in(answer.out.empty() ? answer.err : answer.out);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(plain(line));
    }
    if (lines.empty()) {
        lines.push_back("no answer: the check ended with " + std::to_string(answer.code)
                        + " and said nothing");
    }
    if (answer.code != 0 && answer.out.find("SDL_VIDEO_DRIVER=x11") != std::string::npos) {
        lines.emplace_back("In here: press X for the X11 client, then V to check again.");
    }
    return lines;
}

bool wayland_session() {
    const auto value = [](const char* name) {
        const char* text = SDL_getenv(name);
        return std::string_view{text == nullptr ? "" : text};
    };
    return value("XDG_SESSION_TYPE") == "wayland" || !value("WAYLAND_DISPLAY").empty();
}

// ================================ the text modes ================================

constexpr std::array<OptionSpec, 13> kOptions{{
    {"--print", "", "open no window: print the command line the selections below make, and exit"},
    {"--list-missions", "",
     "open no window: print every mission protekt-map missions lists in missions/, whether it can "
     "be watched, and its description; one that is refused is there with the reason"},
    {"--list-gpus", "",
     "open no window: print the devices protekt-game --gpu list names, each with the command that "
     "picks it; exits as that command does"},
    {"--scenario", "DIR", "with --print: the mission, one of --list-missions"},
    {"--alien", "", "with --print: play the alien side"},
    {"--watch", "", "with --print: watch both sides' scripts fight (needs --scenario)"},
    {"--fog", "", "with --print: fog of war on, whatever the mission says"},
    {"--no-fog", "", "with --print: fog of war off"},
    {"--gpu", "NAME", "with --print: the Vulkan device, by name; not looked up, so it needs none"},
    {"--time-of-day", "NAME", "with --print: a name protekt-game --list-times prints"},
    {"--day-length", "MINUTES",
     "with --print: minutes of play for one day, in the bounds protekt-game --list-times prints"},
    {"--fullscreen", "", "with --print: start in full screen"},
    {"--x11", "",
     "with --print: the game as an X11 client, SDL_VIDEO_DRIVER=x11 in its environment (on Wayland "
     "NVIDIA's driver may make no swapchain)"},
}};

constexpr HelpPage kHelp{
    "protekt-launcher", "[--print [SELECTIONS] | --list-missions | --list-gpus]",
    "Composes a protekt-game command line, shows it, and runs it. With no option it opens a "
    "window:\n"
    "arrows or J K move, Tab changes column, Left Right change an option, Enter launches, X is "
    "the\n"
    "X11 client, V checks that a window opens on the device, C prints the command, Esc quits.\n"
    "It keeps no settings: every selection is a flag of the command it shows, and any other flag "
    "of\n"
    "protekt-game is added by typing that command.\n"
    "Exit status: 0 success, 1 nothing to list, 2 a bad command line, 4 no window or no device.",
    kOptions};

constexpr std::string_view kName = "protekt-launcher: ";

int list_missions() {
    const Missions missions = find_missions();
    if (missions.list.empty()) {
        std::cerr << kName << no_missions(missions) << '\n';
        return 1;
    }
    for (const Mission& mission : missions.list) {
        std::cout << mission.path << "  [" << verdict_text(mission) << "]\n";
        for (const std::string* text : {&mission.complaint, &mission.text}) {
            if (!text->empty()) {
                std::cout << "    " << *text << '\n';
            }
        }
    }
    return 0;
}

int list_gpus() {
    const Devices devices = read_devices(ask(devices_question()));
    bool nvidia = false;
    for (const Device& device : devices.list) {
        if (!device.readable) {
            std::cout << "  UNREADABLE (" << device.about << ")\n";
            continue;
        }
        nvidia = nvidia || device.nvidia;
        std::cout << (device.picked ? "* " : "  ") << device.name << "  [" << device.about << "]\n";
        Choice choice;
        choose(choice, device);
        std::cout << "    "
                  << (device.reachable ? line_of(compose(game_program(), choice)).whole()
                                       : "(no flag picks this one)")
                  << '\n';
    }
    if (!devices.list.empty()) {
        std::cout << "* = the device a run with no --gpu picks\n";
    }
    if (nvidia && wayland_session()) {
        std::cout << "This session is Wayland, where NVIDIA's own driver may refuse a swapchain: "
                     "--x11 runs the game as an X11 client\n";
    }
    if (!devices.complaint.empty()) {
        std::cerr << kName << devices.complaint << '\n';
    }
    return devices.code;
}

/// What the words asked for. `error` is why they are refused.
struct Request {
    bool help = false;
    bool print = false;
    bool missions = false;
    bool gpus = false;
    bool selected = false; ///< any selection was given
    Choice choice{};
    std::string error{};
};

/// Takes one flag that has a value.
void read_value(std::string_view flag, std::string_view value, Request& request) {
    std::string word{value};
    if (flag == "--gpu") {
        if (value.empty() || value == "list" || value == "check") {
            request.error = "--gpu wants a device's name; --list-gpus prints them";
        }
    } else if (flag == "--time-of-day") {
        if (value.empty()) {
            request.error = "--time-of-day wants a name; protekt-game --list-times prints them";
        }
    } else if (flag == "--day-length") {
        int minutes = 0;
        if (!protekt::app::parse_number(value, minutes) || minutes == 0) {
            request.error = "--day-length wants whole minutes, got '" + word + "'";
        }
        word = std::to_string(minutes);
    }
    request.choice.set(flag, word);
    if (word.empty()) {
        request.choice.words.pop_back(); // a mission that is none
    }
}

/// Takes one flag that stands alone.
void read_switch(std::string_view flag, Request& request) {
    if (flag == "--x11") {
        request.choice.x11 = true;
        return;
    }
    const cli::Row* row = cli::find_row(flag);
    const std::string_view group = row == nullptr ? std::string_view{} : row->group;
    for (const std::string_view other : cli::members(group)) {
        if (!group.empty() && request.choice.find(other) != nullptr) {
            const cli::Rule once{cli::Kind::AtMostOne, group, {}, cli::kOneChoice, ""};
            request.error = cli::sentence(once, cli::members(group));
        }
    }
    request.choice.set(flag, "");
}

Request read_words(std::span<char* const> words) {
    Request request;
    for (std::size_t i = 0; i < words.size() && request.error.empty(); ++i) {
        const std::string_view word{words[i]};
        if (protekt::app::is_help(word)) {
            request.help = true;
            return request;
        }
        const OptionSpec* option = protekt::app::find_option(kOptions, word);
        if (option == nullptr) {
            request.error = "unknown option '" + std::string{word} + "' (try --help)";
        } else if (word == "--print") {
            request.print = true;
        } else if (word == "--list-missions") {
            request.missions = true;
        } else if (word == "--list-gpus") {
            request.gpus = true;
        } else {
            request.selected = true;
            if (option->operands.empty()) {
                read_switch(word, request);
            } else if (i + 1 == words.size()) {
                request.error = std::string{word} + " needs a value";
            } else {
                read_value(word, words[++i], request);
            }
        }
    }
    const int modes = int{request.print} + int{request.missions} + int{request.gpus};
    if (!request.error.empty()) {
        return request;
    }
    if (modes > 1) {
        request.error = "--print, --list-missions and --list-gpus: give one";
    } else if (request.selected && !request.print) {
        request.error = "selections on the command line need --print; in the window they are made "
                        "in the window";
    } else if (request.choice.find("--watch") != nullptr
               && request.choice.find("--scenario") == nullptr) {
        request.error = "--watch watches a mission's scripts, and no --scenario was given";
    }
    // One order of the words, whatever order they were given in.
    std::ranges::sort(request.choice.words, {}, [](const Word& word) {
        return protekt::app::find_option(kOptions, word.flag) - kOptions.data();
    });
    return request;
}

/// `--print`: asks what it needs to check the selections and starts no game. It works where the
/// game would not, so what nobody is there to answer for is printed as it was given, and it says
/// so.
int print_command(Choice choice) {
    const auto unchecked = [](std::string_view flag, const std::string& why) {
        std::cerr << kName << flag << " is not checked: " << why << '\n';
    };
    const auto replace_mission = [&choice](const std::string& path) {
        std::ranges::find(choice.words, "--scenario", &Word::flag)->value = path; // in its place
    };
    if (const std::string mission = choice.value("--scenario"); !mission.empty()) {
        fs::path wanted = fs::path{mission}.lexically_normal();
        if (!wanted.has_filename()) {
            wanted = wanted.parent_path(); // `missions/easy/`
        }
        const Missions missions = find_missions();
        const auto found = std::ranges::find_if(missions.list, [&](const Mission& one) {
            return fs::path{one.path}.lexically_normal() == wanted || near(wanted) == one.path;
        });
        if (found != missions.list.end()) {
            replace_mission(found->path);
        } else if (!missions.failure.empty()) {
            unchecked("--scenario", missions.failure);
            replace_mission(wanted.string());
        } else {
            std::cerr << kName << "no mission '" << mission << "'; ";
            if (missions.list.empty()) {
                std::cerr << no_missions(missions);
            } else {
                std::cerr << "there are:";
                for (const Mission& one : missions.list) {
                    std::cerr << ' ' << one.path;
                }
            }
            std::cerr << '\n';
            return 2;
        }
    }
    if (choice.find("--time-of-day") != nullptr || choice.find("--day-length") != nullptr) {
        const std::string source{kListTimes};
        const Listing times = read_listing(source, ask(listing_question(source)));
        if (!times.failure.empty()) {
            unchecked("the light", times.failure);
        } else if (const std::string why = light_refusal(choice, times); !why.empty()) {
            std::cerr << kName << why << '\n';
            return 2;
        }
    }
    std::cout << line_of(compose(game_program(), choice)).whole() << '\n';
    return 0;
}

// ================================ the font ================================

/// ASCII 32..126, eight rows a letter from the top, the LOWEST bit the leftmost pixel. The letters
/// are the public-domain font8x8 (Daniel Hepper, after the IBM PC's).
constexpr std::size_t kGlyphs = 95;
constexpr std::array<std::array<std::uint8_t, 8>, kGlyphs> kFont{{
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // space
    {0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00}, // !
    {0x36, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // "
    {0x36, 0x36, 0x7F, 0x36, 0x7F, 0x36, 0x36, 0x00}, // #
    {0x0C, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x0C, 0x00}, // $
    {0x00, 0x63, 0x33, 0x18, 0x0C, 0x66, 0x63, 0x00}, // %
    {0x1C, 0x36, 0x1C, 0x6E, 0x3B, 0x33, 0x6E, 0x00}, // &
    {0x06, 0x06, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00}, // '
    {0x18, 0x0C, 0x06, 0x06, 0x06, 0x0C, 0x18, 0x00}, // (
    {0x06, 0x0C, 0x18, 0x18, 0x18, 0x0C, 0x06, 0x00}, // )
    {0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00}, // *
    {0x00, 0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x00}, // +
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x06}, // ,
    {0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00}, // -
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00}, // .
    {0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x01, 0x00}, // /
    {0x3E, 0x63, 0x73, 0x7B, 0x6F, 0x67, 0x3E, 0x00}, // 0
    {0x0C, 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x00}, // 1
    {0x1E, 0x33, 0x30, 0x1C, 0x06, 0x33, 0x3F, 0x00}, // 2
    {0x1E, 0x33, 0x30, 0x1C, 0x30, 0x33, 0x1E, 0x00}, // 3
    {0x38, 0x3C, 0x36, 0x33, 0x7F, 0x30, 0x78, 0x00}, // 4
    {0x3F, 0x03, 0x1F, 0x30, 0x30, 0x33, 0x1E, 0x00}, // 5
    {0x1C, 0x06, 0x03, 0x1F, 0x33, 0x33, 0x1E, 0x00}, // 6
    {0x3F, 0x33, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x00}, // 7
    {0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E, 0x00}, // 8
    {0x1E, 0x33, 0x33, 0x3E, 0x30, 0x18, 0x0E, 0x00}, // 9
    {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x00}, // :
    {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x06}, // ;
    {0x18, 0x0C, 0x06, 0x03, 0x06, 0x0C, 0x18, 0x00}, // <
    {0x00, 0x00, 0x3F, 0x00, 0x00, 0x3F, 0x00, 0x00}, // =
    {0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00}, // >
    {0x1E, 0x33, 0x30, 0x18, 0x0C, 0x00, 0x0C, 0x00}, // ?
    {0x3E, 0x63, 0x7B, 0x7B, 0x7B, 0x03, 0x1E, 0x00}, // @
    {0x0C, 0x1E, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x00}, // A
    {0x3F, 0x66, 0x66, 0x3E, 0x66, 0x66, 0x3F, 0x00}, // B
    {0x3C, 0x66, 0x03, 0x03, 0x03, 0x66, 0x3C, 0x00}, // C
    {0x1F, 0x36, 0x66, 0x66, 0x66, 0x36, 0x1F, 0x00}, // D
    {0x7F, 0x46, 0x16, 0x1E, 0x16, 0x46, 0x7F, 0x00}, // E
    {0x7F, 0x46, 0x16, 0x1E, 0x16, 0x06, 0x0F, 0x00}, // F
    {0x3C, 0x66, 0x03, 0x03, 0x73, 0x66, 0x7C, 0x00}, // G
    {0x33, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00}, // H
    {0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, // I
    {0x78, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E, 0x00}, // J
    {0x67, 0x66, 0x36, 0x1E, 0x36, 0x66, 0x67, 0x00}, // K
    {0x0F, 0x06, 0x06, 0x06, 0x46, 0x66, 0x7F, 0x00}, // L
    {0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x00}, // M
    {0x63, 0x67, 0x6F, 0x7B, 0x73, 0x63, 0x63, 0x00}, // N
    {0x1C, 0x36, 0x63, 0x63, 0x63, 0x36, 0x1C, 0x00}, // O
    {0x3F, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x0F, 0x00}, // P
    {0x1E, 0x33, 0x33, 0x33, 0x3B, 0x1E, 0x38, 0x00}, // Q
    {0x3F, 0x66, 0x66, 0x3E, 0x36, 0x66, 0x67, 0x00}, // R
    {0x1E, 0x33, 0x07, 0x0E, 0x38, 0x33, 0x1E, 0x00}, // S
    {0x3F, 0x2D, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, // T
    {0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3F, 0x00}, // U
    {0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00}, // V
    {0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00}, // W
    {0x63, 0x63, 0x36, 0x1C, 0x1C, 0x36, 0x63, 0x00}, // X
    {0x33, 0x33, 0x33, 0x1E, 0x0C, 0x0C, 0x1E, 0x00}, // Y
    {0x7F, 0x63, 0x31, 0x18, 0x4C, 0x66, 0x7F, 0x00}, // Z
    {0x1E, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1E, 0x00}, // [
    {0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x40, 0x00}, // backslash
    {0x1E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x00}, // ]
    {0x08, 0x1C, 0x36, 0x63, 0x00, 0x00, 0x00, 0x00}, // ^
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF}, // _
    {0x0C, 0x0C, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00}, // `
    {0x00, 0x00, 0x1E, 0x30, 0x3E, 0x33, 0x6E, 0x00}, // a
    {0x07, 0x06, 0x06, 0x3E, 0x66, 0x66, 0x3B, 0x00}, // b
    {0x00, 0x00, 0x1E, 0x33, 0x03, 0x33, 0x1E, 0x00}, // c
    {0x38, 0x30, 0x30, 0x3E, 0x33, 0x33, 0x6E, 0x00}, // d
    {0x00, 0x00, 0x1E, 0x33, 0x3F, 0x03, 0x1E, 0x00}, // e
    {0x1C, 0x36, 0x06, 0x0F, 0x06, 0x06, 0x0F, 0x00}, // f
    {0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x1F}, // g
    {0x07, 0x06, 0x36, 0x6E, 0x66, 0x66, 0x67, 0x00}, // h
    {0x0C, 0x00, 0x0E, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, // i
    {0x30, 0x00, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E}, // j
    {0x07, 0x06, 0x66, 0x36, 0x1E, 0x36, 0x67, 0x00}, // k
    {0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, // l
    {0x00, 0x00, 0x33, 0x7F, 0x7F, 0x6B, 0x63, 0x00}, // m
    {0x00, 0x00, 0x1F, 0x33, 0x33, 0x33, 0x33, 0x00}, // n
    {0x00, 0x00, 0x1E, 0x33, 0x33, 0x33, 0x1E, 0x00}, // o
    {0x00, 0x00, 0x3B, 0x66, 0x66, 0x3E, 0x06, 0x0F}, // p
    {0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x78}, // q
    {0x00, 0x00, 0x3B, 0x6E, 0x66, 0x06, 0x0F, 0x00}, // r
    {0x00, 0x00, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x00}, // s
    {0x08, 0x0C, 0x3E, 0x0C, 0x0C, 0x2C, 0x18, 0x00}, // t
    {0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x6E, 0x00}, // u
    {0x00, 0x00, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00}, // v
    {0x00, 0x00, 0x63, 0x6B, 0x7F, 0x7F, 0x36, 0x00}, // w
    {0x00, 0x00, 0x63, 0x36, 0x1C, 0x36, 0x63, 0x00}, // x
    {0x00, 0x00, 0x33, 0x33, 0x33, 0x3E, 0x30, 0x1F}, // y
    {0x00, 0x00, 0x3F, 0x19, 0x0C, 0x26, 0x3F, 0x00}, // z
    {0x38, 0x0C, 0x0C, 0x07, 0x0C, 0x0C, 0x38, 0x00}, // {
    {0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x00}, // |
    {0x07, 0x0C, 0x0C, 0x38, 0x0C, 0x0C, 0x07, 0x00}, // }
    {0x6E, 0x3B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // ~
}};
constexpr int kCell = 8;

// ================================ drawing ================================

struct Colour {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
};
/// The whole palette. Every other shade is a blend of two of these.
constexpr Colour kNight{0x0A, 0x0E, 0x12};
constexpr Colour kGrid{0x12, 0x19, 0x1F};
constexpr Colour kInk{0xC8, 0xD2, 0xD8};
constexpr Colour kDim{0x5A, 0x6A, 0x72};
constexpr Colour kAmber{0xE8, 0xB2, 0x4C};

/// Half of each.
constexpr Colour blend(Colour a, Colour b) {
    return {static_cast<std::uint8_t>((a.r + b.r) / 2), static_cast<std::uint8_t>((a.g + b.g) / 2),
            static_cast<std::uint8_t>((a.b + b.b) / 2)};
}

/// What cannot be had: under `kDim`, and still to be read.
constexpr Colour kOff = blend(kGrid, kDim);

struct Box {
    int x;
    int y;
    int w;
    int h;
};

/// `text` in lines of at most `width` letters, broken at spaces where there are any.
std::vector<std::string> wrapped(std::string_view text, std::size_t width) {
    std::vector<std::string> lines;
    width = std::max<std::size_t>(width, 1);
    while (text.size() > width) {
        const std::size_t space = text.rfind(' ', width);
        const bool at_space = space != std::string_view::npos && space > 0;
        lines.emplace_back(text.substr(0, at_space ? space : width));
        text.remove_prefix(at_space ? space + 1 : width);
    }
    lines.emplace_back(text);
    return lines;
}

/// `text` in at most `width` letters, three dots at the end when it was longer.
std::string shortened(const std::string& text, std::size_t width) {
    constexpr std::string_view kDots = "...";
    if (text.size() <= width || width <= kDots.size()) {
        return text.substr(0, width);
    }
    return text.substr(0, width - kDots.size()) + std::string{kDots};
}

std::size_t letters(int width, int scale) {
    return static_cast<std::size_t>(std::max(0, width / (kCell * scale)));
}

/// The renderer, the font's one texture, and the four things the window is made of.
class Canvas {
public:
    explicit Canvas(SDL_Renderer* renderer) : renderer_{renderer} {
        constexpr int kWidth = static_cast<int>(kGlyphs) * kCell;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kWidth) * kCell, 0U);
        for (std::size_t glyph = 0; glyph < kGlyphs; ++glyph) {
            for (std::size_t row = 0; row < kCell; ++row) {
                const unsigned bits = kFont.at(glyph).at(row);
                for (std::size_t column = 0; column < kCell; ++column) {
                    if (((bits >> column) & 1U) != 0U) {
                        pixels.at(row * kWidth + glyph * kCell + column) = 0xFFFFFFFFU;
                    }
                }
            }
        }
        font_.reset(SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                      kWidth, kCell));
        SDL_UpdateTexture(font_.get(), nullptr, pixels.data(),
                          kWidth * static_cast<int>(sizeof(std::uint32_t)));
        SDL_SetTextureScaleMode(font_.get(), SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(font_.get(), SDL_BLENDMODE_BLEND);
    }

    [[nodiscard]] bool ready() const { return font_ != nullptr; }

    void clear(Colour c) const {
        SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, SDL_ALPHA_OPAQUE);
        SDL_RenderClear(renderer_);
    }
    void fill(const Box& box, Colour c) const {
        const SDL_FRect rect{static_cast<float>(box.x), static_cast<float>(box.y),
                             static_cast<float>(box.w), static_cast<float>(box.h)};
        SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, SDL_ALPHA_OPAQUE);
        SDL_RenderFillRect(renderer_, &rect);
    }
    void outline(const Box& box, int thick, Colour c) const {
        fill({box.x, box.y, box.w, thick}, c);
        fill({box.x, box.y + box.h - thick, box.w, thick}, c);
        fill({box.x, box.y, thick, box.h}, c);
        fill({box.x + box.w - thick, box.y, thick, box.h}, c);
    }
    /// Draws printable ASCII; `spacing` is what follows each letter beside its own cell.
    void text(int x, int y, int scale, Colour c, std::string_view words, int spacing = 0) const {
        SDL_SetTextureColorMod(font_.get(), c.r, c.g, c.b);
        const auto size = static_cast<float>(kCell * scale);
        for (const char letter : words) {
            if (letter > ' ' && letter <= '~') {
                const SDL_FRect from{static_cast<float>((letter - ' ') * kCell), 0.0F,
                                     static_cast<float>(kCell), static_cast<float>(kCell)};
                const SDL_FRect to{static_cast<float>(x), static_cast<float>(y), size, size};
                SDL_RenderTexture(renderer_, font_.get(), &from, &to);
            }
            x += kCell * scale + spacing;
        }
    }

private:
    SDL_Renderer* renderer_;
    TexturePtr font_{};
};

/// The sky: the same stars at every launch, in three depths that drift at three speeds.
class Stars {
public:
    Stars() {
        constexpr std::uint64_t kSeed = 191;
        protekt::rng::SplitMix64 random{kSeed};
        for (Star& star : stars_) {
            star.x = random.bounded(kSteps);
            star.y = random.bounded(kSteps);
            star.depth = 1 + random.bounded(kDepths);
        }
    }
    void draw(const Canvas& canvas, int width, int height, double seconds) const {
        constexpr double kPixelsASecond = 1.5; // the farthest; the nearest goes three times as fast
        for (const Star& star : stars_) {
            const double drift = seconds * kPixelsASecond * star.depth;
            const double x = std::fmod(static_cast<double>(star.x) / kSteps * width + drift, width);
            const double y = static_cast<double>(star.y) / kSteps * height;
            canvas.fill({static_cast<int>(x), static_cast<int>(y), 1, 1},
                        star.depth == 1   ? blend(kGrid, kDim)
                        : star.depth == 2 ? kDim
                                          : blend(kDim, kInk));
        }
    }

private:
    static constexpr std::uint32_t kSteps = 1U << 16U;
    static constexpr std::uint32_t kDepths = 3;
    struct Star {
        std::uint32_t x = 0;
        std::uint32_t y = 0;
        std::uint32_t depth = 1;
    };
    std::array<Star, 260> stars_{};
};

/// Sizes at this window: lengths scale with it, letters by whole numbers only.
struct Scale {
    double s;
    [[nodiscard]] int px(int length) const { return static_cast<int>(std::lround(length * s)); }
    [[nodiscard]] int font(int size) const {
        return std::clamp(static_cast<int>(std::floor(size * s)), 1, 3);
    }
};

// ================================ the window ================================

/// One row of the OPTIONS list: a name and the values it steps through, the first adding no flag.
struct Option {
    std::string name{};
    std::vector<std::string> values{};
    std::vector<Word> words{}; ///< what each value after the first adds to the line
    std::size_t at = 0;
    std::string off{};    ///< why it has nothing to step through, when it has not
    bool abreast = false; ///< all its values are on the row at once, the chosen one marked

    /// What it adds to the line now, or null.
    [[nodiscard]] const Word* chosen() const {
        return at == 0 || at > words.size() ? nullptr : &words.at(at - 1);
    }
    void add(const std::string& value, const Word& word) {
        values.push_back(value);
        words.push_back(word);
    }
};
enum class Column : std::uint8_t { Missions, Devices, Options };

constexpr std::string_view kX11Row = "X11 CLIENT"; // no flag of the game's, so not in its table

/// The rows of the table that have a column of their own.
bool has_a_column(std::string_view flag) { return flag == "--scenario" || flag == "--gpu"; }

/// `--time-of-day` as the name of a row.
std::string row_name(std::string_view flag) {
    std::string name{flag.substr(std::min(flag.find_first_not_of('-'), flag.size()))};
    std::ranges::transform(name, name.begin(), [](char c) {
        return c == '-' ? ' ' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return name;
}

/// What is offered of `bounds`: a few, because the row is stepped through, and the most there is.
/// The command line takes any.
std::vector<int> steps_in(const Bounds& bounds) {
    std::vector<int> steps;
    for (const int step : {1, 5, 10, 20, 30, 60, 120}) {
        if (step >= bounds.least && step < bounds.most) {
            steps.push_back(step);
        }
    }
    steps.push_back(bounds.most);
    return steps;
}

using Listings = std::map<std::string, Listing>; ///< by the words that ask for each

/// The values of a row that takes one.
void offer_values(const TableRow& row, const Listings& listings, Option& option) {
    std::vector<std::string> values = row.values;
    if (!row.values_from.empty()) {
        const auto listing = listings.find(row.values_from);
        if (listing == listings.end()) {
            option.off = "asking protekt-game ...";
            return;
        }
        values = listing->second.values_of(row.name);
        option.off = plain(listing->second.failure);
    }
    if (const std::optional<Bounds> bounds = bounds_of(values); bounds.has_value()) {
        for (const int step : steps_in(*bounds)) {
            option.add(std::to_string(step) + (row.name == "--day-length" ? " min" : ""),
                       {row.name, std::to_string(step)});
        }
    } else {
        for (const std::string& value : values) {
            option.add(plain(value), {row.name, value});
        }
    }
    if (values.empty() && option.off.empty()) {
        option.off = row.values_from.empty()
                         ? "type it: " + row.name + " takes any"
                         : "no value for " + row.name + " in " + plain(row.values_from);
    }
}

/// The OPTIONS list: a row for each flag of the game's table, and for each group of them, and ours.
std::vector<Option> make_options(const Table& table, const Listings& listings) {
    std::vector<Option> options;
    if (!table.failure.empty()) {
        options.push_back({.name = "THE GAME'S", .values = {""}, .off = plain(table.failure)});
    }
    std::string group; // the one the last row is of
    for (const TableRow& row : table.rows) {
        if (has_a_column(row.name)) {
            continue;
        }
        if (row.group.empty() || row.group != group) {
            options.push_back({.name = row_name(row.group.empty() ? row.name : row.group),
                               .values = {row.fallback},
                               .abreast = !row.group.empty()
                                          && table.groups.at(row.group) == cli::Kind::ExactlyOne});
        }
        group = row.group;
        if (row.takes_value) {
            offer_values(row, listings, options.back());
        } else {
            options.back().add(row.values.empty() ? "on" : row.values.front(), {row.name, ""});
        }
    }
    options.push_back({.name = std::string{kX11Row}, .values = {"off", "on"}});
    return options;
}

/// How the last game failed.
struct Failure {
    std::string what{};
    std::string line{};
    std::vector<std::string> said{};
};

class Launcher {
public:
    Launcher(SDL_Window* window, SDL_Renderer* renderer)
        : window_{window}, renderer_{renderer}, canvas_{renderer} {}

    int run() {
        if (!canvas_.ready()) {
            std::cerr << kName << "cannot make the font: " << SDL_GetError() << '\n';
            return 4;
        }
        constexpr std::uint64_t kFrameNs = 16'666'667;
        constexpr std::uint64_t kQuietFrameNs = 100'000'000; // while the game has the machine
        while (!(quit_ && game_ == nullptr)) {
            const std::uint64_t began = SDL_GetTicksNS();
            SDL_Event event{};
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_EVENT_QUIT) {
                    quit_ = true;
                } else if (event.type == SDL_EVENT_KEY_DOWN) {
                    press(event.key.key, event.key.repeat);
                }
            }
            if (quit_) {
                // A running game is not cut off, nor its pipe closed under it: we go when it does.
                SDL_HideWindow(window_);
            }
            attend_game();
            attend_questions();
            draw(began);
            const std::uint64_t frame = game_ == nullptr ? kFrameNs : kQuietFrameNs;
            const std::uint64_t took = SDL_GetTicksNS() - began;
            if (took < frame) {
                SDL_DelayNS(frame - took);
            }
        }
        return 0;
    }

private:
    // ---- the choice ----

    /// Device row 0 is "no --gpu"; the listed devices follow it.
    [[nodiscard]] const Device* device() const {
        return device_row_ == 0 ? nullptr : &devices_.list.at(device_row_ - 1);
    }

    /// The mission, then the rest in the table's order, the device where its row is there.
    [[nodiscard]] Choice choice() const {
        Choice choice;
        if (!missions_.list.empty()) {
            choice.set("--scenario", missions_.list.at(mission_row_).path);
        }
        const Device* chosen = device();
        for (const TableRow& row : table_.rows) {
            if (row.name == "--gpu" && chosen != nullptr) {
                choose(choice, *chosen);
            }
            for (const Option& option : options_) {
                if (const Word* word = option.chosen(); word != nullptr && word->flag == row.name) {
                    choice.set(word->flag, word->value);
                }
            }
        }
        if (chosen != nullptr && choice.find("--gpu") == nullptr) {
            choose(choice, *chosen); // there is no table to say where
        }
        choice.x11 = x11();
        return choice;
    }

    [[nodiscard]] bool x11() const { return options_.back().at == 1; }

    /// Makes the OPTIONS list again from what is known now, leaving what was chosen and where the
    /// keys are.
    void renew_options() {
        const std::vector<Option> before = std::exchange(options_, make_options(table_, listings_));
        std::size_t keys_on = 0;
        for (std::size_t i = 0; i < options_.size(); ++i) {
            Option& option = options_.at(i);
            const auto old = std::ranges::find(before, option.name, &Option::name);
            if (old != before.end()) {
                option.at = old->at < option.values.size() ? old->at : 0;
                keys_on = old - before.begin() == static_cast<std::ptrdiff_t>(option_row_)
                              ? i
                              : keys_on;
            }
        }
        option_row_ = keys_on;
    }

    [[nodiscard]] Command command() const { return compose(game_program_, choice()); }

    /// Whether the device this choice gets is NVIDIA's own driver, on Wayland.
    [[nodiscard]] bool nvidia_on_wayland() const {
        const Device* chosen = device();
        if (chosen == nullptr) {
            const auto picked = std::ranges::find(devices_.list, true, &Device::picked);
            chosen = picked == devices_.list.end() ? nullptr : &*picked;
        }
        return wayland_ && chosen != nullptr && chosen->nvidia;
    }

    // ---- the questions ----

    /// Takes the answers that have come. Until then the window shows that it is asking.
    void attend_questions() {
        if (mission_search_.has_value()) {
            if (std::optional<Missions> found = mission_search_->poll(); found.has_value()) {
                missions_ = *std::move(found);
                mission_search_.reset();
            }
        }
        if (const Answer* answer = heard(devices_asked_); answer != nullptr) {
            devices_ = read_devices(*answer);
            devices_asked_.reset();
        }
        if (const Answer* answer = heard(table_asked_); answer != nullptr) {
            table_ = read_table(*answer);
            table_asked_.reset();
            for (const TableRow& row : table_.rows) {
                if (!has_a_column(row.name) && !row.values_from.empty()) {
                    listings_asked_.try_emplace(row.values_from, listing_question(row.values_from));
                }
            }
            renew_options();
        }
        for (auto asked = listings_asked_.begin(); asked != listings_asked_.end();) {
            if (const Answer* answer = asked->second.poll(); answer != nullptr) {
                listings_[asked->first] = read_listing(asked->first, *answer);
                asked = listings_asked_.erase(asked);
                renew_options();
            } else {
                ++asked;
            }
        }
        if (const Answer* answer = heard(check_asked_); answer != nullptr) {
            check_said_ = check_words(*answer);
            check_asked_.reset();
        }
    }
    static const Answer* heard(std::optional<Question>& question) {
        return question.has_value() ? question->poll() : nullptr;
    }

    void check_device() {
        const Command question = check_question(game_program_, choice());
        const std::string line = line_of(question).whole();
        if (check_asked_.has_value() && line == checked_) {
            return; // it is being asked
        }
        checked_ = line;
        const Device* chosen = device();
        check_said_
            = {"checking " + (chosen == nullptr ? "the game's own pick" : plain(chosen->name))
               + " ..."};
        check_asked_.emplace(question);
    }

    /// Whether the last check was of the device and the client that are chosen now: an answer about
    /// another is not shown.
    [[nodiscard]] bool check_stands() const {
        return !checked_.empty()
               && checked_ == line_of(check_question(game_program_, choice())).whole();
    }

    // ---- the keys ----

    void press(SDL_Keycode key, bool repeat) {
        if (game_ != nullptr) {
            return; // the keys are the game's
        }
        if (failure_.has_value()) {
            if (!repeat) {
                failure_.reset(); // any key, and that is all it does
            }
            return;
        }
        printed_ = false;
        switch (key) {
        case SDLK_UP:
        case SDLK_K:
            move(-1);
            break;
        case SDLK_DOWN:
        case SDLK_J:
            move(1);
            break;
        case SDLK_LEFT:
            turn(-1);
            break;
        case SDLK_RIGHT:
            turn(1);
            break;
        default:
            if (!repeat) {
                press_once(key);
            }
        }
    }

    void press_once(SDL_Keycode key) {
        switch (key) {
        case SDLK_TAB:
            column_ = column_ == Column::Missions  ? Column::Devices
                      : column_ == Column::Devices ? Column::Options
                                                   : Column::Missions;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            launch();
            break;
        case SDLK_X:
            options_.back().at ^= 1U;
            break;
        case SDLK_V:
            check_device();
            break;
        case SDLK_C:
            std::cout << line_of(command()).whole() << '\n' << std::flush;
            printed_ = true;
            break;
        case SDLK_ESCAPE:
            quit_ = true;
            break;
        default:
            break;
        }
    }

    /// The row `by` away, or the same one at the end of a list.
    static std::size_t stepped(std::size_t row, int by, std::size_t rows) {
        if (by < 0) {
            return row == 0 ? 0 : row - 1;
        }
        return row + 1 < rows ? row + 1 : row;
    }

    void move(int by) {
        if (column_ == Column::Missions) {
            mission_row_ = stepped(mission_row_, by, missions_.list.size());
        } else if (column_ == Column::Options) {
            option_row_ = stepped(option_row_, by, options_.size());
        } else {
            // A device that no flag picks is shown and passed over.
            const std::size_t rows = devices_.list.size() + 1;
            for (std::size_t row = device_row_, next = stepped(row, by, rows); next != row;
                 row = next, next = stepped(row, by, rows)) {
                if (next == 0 || devices_.list.at(next - 1).reachable) {
                    device_row_ = next;
                    return;
                }
            }
        }
    }

    void turn(int by) {
        if (column_ == Column::Options) {
            Option& option = options_.at(option_row_);
            const std::size_t count = option.values.size();
            option.at = (option.at + (by > 0 ? 1 : count - 1)) % count;
        }
    }

    // ---- the game ----

    void launch() {
        if (mission_search_.has_value()) {
            return; // the line has no mission yet, and the notice says so
        }
        const Command chosen = command();
        running_line_ = line_of(chosen).whole();
        // Flushed before the game writes to the same terminal.
        std::cout << kName << "running: " << running_line_ << '\n' << std::flush;
        said_.clear();
        partial_.clear();
        std::string why;
        game_ = start(chosen, false, why);
        if (game_ == nullptr) {
            std::cerr << kName << why << '\n' << std::flush;
            failure_ = Failure{"IT DID NOT START", running_line_, {plain(why)}};
        }
    }

    /// Passes the game's stderr on to ours, keeping the end of it.
    void hear_game() {
        const std::string text = waiting_on(game_.get(), SDL_PROP_PROCESS_STDERR_POINTER);
        if (text.empty()) {
            return;
        }
        std::cerr << text << std::flush;
        for (const char c : text) {
            if (c == '\n') {
                keep_line();
            } else {
                partial_ += c;
            }
        }
    }
    void keep_line() {
        constexpr std::size_t kKept = 10;
        said_.push_back(plain(partial_));
        partial_.clear();
        if (said_.size() > kKept) {
            said_.pop_front();
        }
    }

    void attend_game() {
        if (game_ == nullptr) {
            return;
        }
        int code = 0;
        const bool over = SDL_WaitProcess(game_.get(), false, &code);
        hear_game(); // after asking, so that nothing it said last is missed
        if (!over) {
            return;
        }
        if (!partial_.empty()) {
            keep_line();
        }
        game_.reset();
        if (code != 0) {
            const std::string what = code < 0
                                         ? "THE GAME WAS KILLED BY SIGNAL " + std::to_string(-code)
                                         : "THE GAME EXITED WITH " + std::to_string(code);
            if (said_.empty()) {
                said_.emplace_back("(it said nothing on stderr)");
            }
            failure_ = Failure{what, running_line_, {said_.begin(), said_.end()}};
        }
    }

    // ---- the picture ----

    void draw(std::uint64_t now_ns) {
        int width = 0;
        int height = 0;
        SDL_GetRenderOutputSize(renderer_, &width, &height);
        if (width <= 0 || height <= 0) {
            return;
        }
        constexpr double kNsASecond = 1e9;
        scale_ = Scale{std::min(width / 1280.0, height / 720.0)};
        canvas_.clear(kNight);
        const int step = std::max(8, scale_.px(32));
        for (int x = step; x < width; x += step) {
            canvas_.fill({x, 0, 1, height}, kGrid);
        }
        for (int y = step; y < height; y += step) {
            canvas_.fill({0, y, width, 1}, kGrid);
        }
        stars_.draw(canvas_, width, height, static_cast<double>(now_ns) / kNsASecond);

        // From the edges in: the margins scale, and what is between them is shared out.
        const int left = scale_.px(40);
        const int right = width - left;
        const int middle = width / 2;
        const int gap = scale_.px(16);
        draw_title(left, right);
        const int top = scale_.px(84);
        const int strip = height - scale_.px(184);
        // The answer of a check takes its room from the lists, while there is one.
        const int answer
            = check_stands() ? draw_check(left, strip - scale_.px(8), right - left) : 0;
        const int floor = strip - answer;
        const int options = floor - scale_.px(222);
        draw_missions({left, top, middle - gap - left, floor - scale_.px(40) - top});
        draw_devices({middle + gap, top, right - middle - gap, options - scale_.px(14) - top});
        draw_options({middle + gap, options, right - middle - gap, scale_.px(182)});
        draw_notice(left, floor - scale_.px(26), right - left);
        draw_strip({left, strip, right - left, scale_.px(100)}, now_ns);
        draw_footer(left, height - scale_.px(66), right - left);
        if (failure_.has_value()) {
            draw_failure(*failure_, {left, scale_.px(72), right - left, height - scale_.px(96)});
        }
        SDL_RenderPresent(renderer_);
    }

    void draw_title(int left, int right) const {
        const int big = scale_.font(3);
        const int small = scale_.font(1);
        const int spacing = scale_.px(10);
        canvas_.text(left, scale_.px(26), big, kInk, "PROTEKT", spacing);
        const int after = left + 7 * (kCell * big + spacing) + scale_.px(8);
        canvas_.text(after, scale_.px(26) + kCell * (big - small), small, kDim, "LAUNCHER",
                     spacing / 2);
        const std::string build
            = protekt::version_line().substr(std::string_view{"PROTEKT "}.size());
        canvas_.text(right - static_cast<int>(build.size()) * kCell * small,
                     scale_.px(26) + kCell * (big - small), small, kDim, build);
        canvas_.fill({left, scale_.px(62), right - left, 1}, kAmber);
    }

    /// A column's name, bright on the one the keys are in. Returns the room under it.
    [[nodiscard]] Box draw_heading(const Box& box, std::string_view name, Column column) const {
        const int small = scale_.font(1);
        canvas_.text(box.x, box.y, small, column == column_ ? kInk : kDim, name, 2 * small);
        const int used = kCell * small + scale_.px(10);
        return {box.x, box.y + used, box.w, box.h - used};
    }

    /// Amber: the bar at the left of the row that is chosen, and the outline too in the column the
    /// keys are in.
    void draw_selection(const Box& row, bool focused) const {
        canvas_.fill({row.x, row.y, std::max(2, scale_.px(4)), row.h}, kAmber);
        if (focused) {
            canvas_.outline(row, std::max(1, scale_.px(2)), kAmber);
        }
    }

    /// Which rows of a list show, `first` moved no more than keeps `selected` in view, and the
    /// scrollbar when that is not all of them.
    struct Rows {
        std::size_t first;
        std::size_t end;
        int width;
    };
    Rows scroll(const Box& box, int row_height, std::size_t rows, std::size_t selected,
                std::size_t& first) const {
        const auto room = static_cast<std::size_t>(std::max(1, box.h / row_height));
        if (selected < first) {
            first = selected;
        } else if (selected >= first + room) {
            first = selected - room + 1;
        }
        first = std::min(first, rows > room ? rows - room : 0);
        if (rows <= room) {
            return {first, rows, box.w};
        }
        const int thin = std::max(2, scale_.px(3));
        const int track = static_cast<int>(room) * row_height;
        const int thumb = std::max(thin, track * static_cast<int>(room) / static_cast<int>(rows));
        const int down = (track - thumb) * static_cast<int>(first) / static_cast<int>(rows - room);
        canvas_.fill({box.x + box.w - thin, box.y, thin, track}, kGrid);
        canvas_.fill({box.x + box.w - thin, box.y + down, thin, thumb}, kAmber);
        return {first, first + room, box.w - thin - scale_.px(6)};
    }

    /// A name at the size of names, a size smaller when it does not fit, and cut with dots last.
    void draw_name(int x, int y, int width, Colour c, const std::string& name) const {
        int size = scale_.font(2);
        if (size > 1 && name.size() > letters(width, size)) {
            --size;
            y += kCell; // on the same foot
        }
        canvas_.text(x, y, size, c, shortened(name, letters(width, size)));
    }

    /// Up to `most` lines of small print, the last cut with dots when there is more.
    void draw_small(int x, int y, int width, Colour c, const std::string& text,
                    std::size_t most) const {
        const int small = scale_.font(1);
        std::vector<std::string> lines = wrapped(text, letters(width, small));
        if (lines.size() > most) {
            lines.at(most - 1) = shortened(lines.at(most - 1) + " " + lines.at(most) + " ...",
                                           letters(width, small));
            lines.resize(most);
        }
        for (const std::string& line : lines) {
            canvas_.text(x, y, small, c, line);
            y += kCell * small + scale_.px(4);
        }
    }

    void draw_missions(const Box& column) {
        const Box box = draw_heading(column, "MISSIONS", Column::Missions);
        if (mission_search_.has_value()) {
            draw_small(box.x, box.y, box.w, kDim, "asking protekt-map which there are ...", 1);
            return;
        }
        if (missions_.list.empty()) {
            draw_small(box.x, box.y, box.w, kInk, no_missions(missions_), 6);
            return;
        }
        const int small = scale_.font(1);
        const int name = kCell * scale_.font(2);
        const int pad = scale_.px(8);
        const int height = 2 * pad + name + scale_.px(7) + 2 * kCell * small + scale_.px(4);
        const Rows rows = scroll(box, height + scale_.px(2), missions_.list.size(), mission_row_,
                                 first_mission_);
        for (std::size_t i = rows.first; i < rows.end; ++i) {
            const Mission& mission = missions_.list.at(i);
            const int y = box.y + static_cast<int>(i - rows.first) * (height + scale_.px(2));
            if (i == mission_row_) {
                draw_selection({box.x, y, rows.width, height}, column_ == Column::Missions);
            }
            const int x = box.x + scale_.px(16);
            const int inner = rows.width - scale_.px(28);
            const bool clean = mission.complaint.empty();
            const std::string_view verdict = verdict_text(mission);
            const int verdict_width = static_cast<int>(verdict.size()) * kCell * small;
            canvas_.text(x + inner - verdict_width, y + pad + (name - kCell * small) / 2, small,
                         clean ? kDim : kInk, verdict);
            draw_name(x, y + pad, inner - verdict_width - scale_.px(12), kInk,
                      plain(fs::path{mission.path}.filename().string()));
            draw_small(x, y + pad + name + scale_.px(7), inner, kDim,
                       clean ? mission.text : mission.complaint, 2);
        }
    }

    void draw_devices(const Box& column) {
        const Box box = draw_heading(column, "DEVICES", Column::Devices);
        const int small = scale_.font(1);
        const int name = kCell * scale_.font(2);
        const int pad = scale_.px(7);
        const int height = 2 * pad + name + scale_.px(6) + kCell * small;
        const Rows rows = scroll(box, height + scale_.px(2), devices_.list.size() + 1, device_row_,
                                 first_device_);
        for (std::size_t i = rows.first; i < rows.end; ++i) {
            const int y = box.y + static_cast<int>(i - rows.first) * (height + scale_.px(2));
            if (i == device_row_) {
                draw_selection({box.x, y, rows.width, height}, column_ == Column::Devices);
            }
            const Device* one = i == 0 ? nullptr : &devices_.list.at(i - 1);
            const int x = box.x + scale_.px(16);
            const int inner = rows.width - scale_.px(28);
            draw_name(x, y + pad, inner, one == nullptr || one->reachable ? kInk : kDim,
                      one == nullptr ? "the game's own pick" : plain(one->name));
            draw_small(x, y + pad + name + scale_.px(6), inner, kDim, device_text(one), 1);
        }
    }

    [[nodiscard]] std::string device_text(const Device* one) const {
        if (one == nullptr) {
            const auto picked = std::ranges::find(devices_.list, true, &Device::picked);
            if (picked != devices_.list.end()) {
                return "no --gpu: " + plain(picked->name);
            }
            return devices_.complaint.empty() ? "no --gpu" : plain(first_line(devices_.complaint));
        }
        std::string text = one->about;
        if (one->picked) {
            text = "DEFAULT, " + text;
        }
        return one->readable && !one->reachable ? "no flag picks it, " + text : text;
    }

    void draw_options(const Box& column) const {
        const Box box = draw_heading(column, "OPTIONS", Column::Options);
        const int size = scale_.font(2);
        constexpr std::size_t kRoomFor = 6; // fewer rows are no taller
        const int height = box.h / static_cast<int>(std::max(kRoomFor, options_.size()));
        for (std::size_t i = 0; i < options_.size(); ++i) {
            const Option& option = options_.at(i);
            const int y = box.y + static_cast<int>(i) * height;
            const int text_y = y + (height - kCell * size) / 2;
            const bool here = column_ == Column::Options && i == option_row_;
            if (here) {
                draw_selection({box.x, y, box.w, height}, true);
            }
            const bool off = !option.off.empty();
            canvas_.text(box.x + scale_.px(16), text_y, size, off ? kOff : kDim, option.name);
            if (off) {
                const int small = scale_.font(1);
                draw_small(box.x + scale_.px(230), y + (height - kCell * small) / 2,
                           box.w - scale_.px(238), kDim, option.off, 1);
                continue;
            }
            if (option.abreast && abreast_width(option, size) <= box.w - scale_.px(238)) {
                draw_abreast(box.x + scale_.px(230), text_y, size, option, here);
                continue;
            }
            const std::string value
                = here ? "< " + option.values.at(option.at) + " >" : option.values.at(option.at);
            canvas_.text(box.x + scale_.px(230), text_y, size,
                         option.at == 0 && !here ? kDim : kInk, value);
        }
    }

    static int abreast_width(const Option& option, int size) {
        std::size_t cells = 0;
        for (const std::string& value : option.values) {
            cells += value.size() + 2; // and the brackets
        }
        return static_cast<int>(cells) * kCell * size;
    }

    /// Every value of a row: the chosen one bright and in brackets, which point where the keys are
    /// on it. Each has the brackets' room always, so that nothing moves when the choice does.
    void draw_abreast(int x, int y, int size, const Option& option, bool here) const {
        for (std::size_t i = 0; i < option.values.size(); ++i) {
            const std::string& value = option.values.at(i);
            const bool chosen = i == option.at;
            const std::string text = !chosen ? " " + value + " "
                                     : here  ? "<" + value + ">"
                                             : "[" + value + "]";
            canvas_.text(x, y, size, chosen ? kInk : kDim, text);
            x += static_cast<int>(text.size()) * kCell * size;
        }
    }

    /// The one line between the lists and the command: what he needs to know now.
    void draw_notice(int x, int y, int width) const {
        std::string text;
        if (game_ != nullptr) {
            text = "RUNNING. The launcher waits for the game to end.";
        } else if (mission_search_.has_value()) {
            text = "Asking which missions there are: ENTER waits for that.";
        } else if (printed_) {
            text = "The command is on stdout, to paste.";
        } else if (column_ == Column::Options && !options_.at(option_row_).off.empty()) {
            text = "Not to be had: " + options_.at(option_row_).off;
        } else if (nvidia_on_wayland()) {
            text = x11() ? "X11 client: around NVIDIA's driver refusing Wayland."
                         : "NVIDIA's driver may refuse this Wayland session: X = X11 client.";
        } else if (!missions_.list.empty() && !missions_.list.at(mission_row_).complaint.empty()) {
            text = "This mission is REFUSED: the game will not start it.";
        } else if (!missions_.list.empty() && !missions_.list.at(mission_row_).watchable
                   && choice().find("--watch") != nullptr) {
            text = "This mission scripts one side: the game will not watch it.";
        }
        draw_name(x, y, width, kInk, text);
    }

    /// What the check of the device said, in a box whose foot is at `foot`. Returns the height it
    /// took, the gap under it too.
    [[nodiscard]] int draw_check(int x, int foot, int width) const {
        constexpr std::size_t kMost = 5;
        const int pad = scale_.px(7);
        const int inner = width - 2 * scale_.px(14);
        const bool one_line = check_said_.size() == 1
                              && check_said_.front().size() <= letters(inner, scale_.font(2));
        const int size = one_line ? scale_.font(2) : scale_.font(1);
        std::vector<std::string> lines;
        for (const std::string& said : check_said_) {
            std::ranges::move(wrapped(said, letters(inner, size)), std::back_inserter(lines));
        }
        if (lines.size() > kMost) {
            lines.resize(kMost);
            lines.back() = shortened(lines.back() + " ...", letters(inner, size));
        }
        const int step = kCell * size + scale_.px(4);
        const int height = static_cast<int>(lines.size()) * step + 2 * pad;
        canvas_.fill({x, foot - height, width, height}, kNight);
        canvas_.outline({x, foot - height, width, height}, 1, kDim);
        int y = foot - height + pad + scale_.px(2);
        for (const std::string& line : lines) {
            canvas_.text(x + scale_.px(14), y, size, kInk, line);
            y += step;
        }
        return height + scale_.px(8);
    }

    /// The command, typed out: what is still right stays, and one letter a frame follows it.
    void draw_strip(const Box& box, std::uint64_t now_ns) {
        const Line line = line_of(command());
        const std::string whole = plain(line.whole());
        if (whole != target_) {
            const auto same = std::ranges::mismatch(whole, target_);
            typed_ = std::min(typed_, static_cast<std::size_t>(same.in1 - whole.begin()));
            target_ = whole;
        }
        typed_ = std::min(typed_ + 1, whole.size());

        canvas_.fill(box, kNight);
        canvas_.outline(box, 1, kDim);
        const int pad = scale_.px(14);
        int size = scale_.font(2);
        const auto rows_at = [&](int at) {
            return static_cast<std::size_t>(std::max(1, (box.h - 2 * pad) / (kCell * at * 3 / 2)));
        };
        const std::size_t cells = whole.size() + 1; // and the cursor
        while (size > 1 && cells > rows_at(size) * letters(box.w - 2 * pad, size)) {
            --size;
        }
        const std::size_t across = std::max<std::size_t>(1, letters(box.w - 2 * pad, size));
        // Too long even so (a tiny window): the END is kept, where the typing is, dots before it.
        const std::size_t room = rows_at(size) * across;
        const std::size_t skip = cells > room ? (cells - room + across - 1) / across * across : 0;
        const std::size_t program = line.environment.size();
        const std::size_t arguments = program + line.program.size();
        const auto cell_of = [&](std::size_t i) {
            return std::pair{box.x + pad + static_cast<int>((i - skip) % across) * kCell * size,
                             box.y + pad
                                 + static_cast<int>((i - skip) / across) * kCell * size * 3 / 2};
        };
        for (std::size_t i = skip; i < typed_; ++i) {
            const auto [x, y] = cell_of(i);
            const bool dots = skip > 0 && i < skip + 3;
            canvas_.text(x, y, size, i >= program && i < arguments ? kAmber : kInk,
                         dots ? "." : whole.substr(i, 1));
        }
        constexpr std::uint64_t kHalfBlinkNs = 250'000'000; // 2 Hz
        if (typed_ >= skip && now_ns / kHalfBlinkNs % 2 == 0) {
            const auto [x, y] = cell_of(typed_);
            canvas_.fill({x, y, kCell * size, kCell * size}, kInk);
        }
    }

    void draw_footer(int x, int y, int width) const {
        const int small = scale_.font(1);
        draw_small(x, y, width, kDim,
                   "Any other flag of the game: type this command and add it. docs/CLI.md has them "
                   "all.",
                   1);
        canvas_.text(
            x, y + scale_.px(24), small, kDim,
            shortened("ENTER launch   TAB column   UP/DOWN J/K move   LEFT/RIGHT change an "
                      "option   X x11   V check the device   C print the command   ESC quit",
                      letters(width, small)));
    }

    /// How the last game ended: the command, then the end of what it said.
    void draw_failure(const Failure& failure, const Box& box) const {
        canvas_.fill(box, kNight);
        canvas_.outline(box, 1, kDim);
        const int pad = scale_.px(20);
        const int inner = box.w - 2 * pad;
        const int name = kCell * scale_.font(2);
        const int bottom = box.y + box.h - pad - name;
        draw_name(box.x + pad, box.y + pad, inner, kInk, failure.what);
        const int top = box.y + pad + name + scale_.px(18);
        const auto lay_out = [&](int size, std::vector<std::pair<std::string, Colour>>& lines) {
            lines.clear();
            const auto add = [&](const std::string& text, Colour c) {
                for (std::string& line : wrapped(text, letters(inner, size))) {
                    lines.emplace_back(std::move(line), c);
                }
            };
            add(plain(failure.line), kDim);
            lines.emplace_back("", kDim);
            for (const std::string& said : failure.said) {
                add(said, kInk);
            }
            return top + static_cast<int>(lines.size()) * kCell * size * 3 / 2
                   <= bottom - scale_.px(12);
        };
        std::vector<std::pair<std::string, Colour>> lines;
        int size = scale_.font(2);
        while (!lay_out(size, lines) && size > 1) {
            --size;
        }
        int y = top;
        for (const auto& [text, colour] : lines) {
            canvas_.text(box.x + pad, y, size, colour, text);
            y += kCell * size * 3 / 2;
        }
        draw_name(box.x + pad, bottom, inner, kDim, "any key goes back");
    }

    SDL_Window* window_;
    SDL_Renderer* renderer_;
    Canvas canvas_;
    Stars stars_{};
    Scale scale_{1.0};

    // Asked side by side as the window opens; each is there until its answer has come.
    std::optional<MissionSearch> mission_search_{std::in_place};
    std::optional<Question> devices_asked_{devices_question()};
    std::optional<Question> table_asked_{table_question()};
    std::map<std::string, Question> listings_asked_{}; ///< those the table names, once it has come
    std::optional<Question> check_asked_{};            ///< the V key's
    std::string checked_{}; ///< the line of the last check, and what is to be shown
    std::vector<std::string> check_said_{};

    Missions missions_{};
    Devices devices_{.complaint = "asking protekt-game which there are ..."};
    Table table_{.failure = "asking protekt-game ..."};
    Listings listings_{};
    std::vector<Option> options_ = make_options(table_, listings_); ///< the X11 client's row last
    std::string game_program_ = game_program();
    bool wayland_ = wayland_session();

    Column column_ = Column::Missions;
    std::size_t mission_row_ = 0;
    std::size_t device_row_ = 0;
    std::size_t option_row_ = 0;
    std::size_t first_mission_ = 0;
    std::size_t first_device_ = 0;
    std::string target_{}; ///< the line being typed out, and how much of it is
    std::size_t typed_ = 0;
    bool printed_ = false;
    bool quit_ = false;

    ProcessPtr game_{};
    std::string running_line_{};
    std::deque<std::string> said_{}; ///< the last lines of the game's stderr
    std::string partial_{};
    std::optional<Failure> failure_{};
};

int no_window() {
    std::cerr << kName << "cannot open a window: " << SDL_GetError()
              << "; --print, --list-missions and --list-gpus need none\n";
    return 4;
}

int open_window() {
    // SDL's 2D renderer may itself be Vulkan's, and its software one may borrow a GPU to present:
    // neither here. (An SDL_RENDER_DRIVER of his own still wins.)
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl,opengles2,software");
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
    SDL_SetAppMetadata("PROTEKT launcher", std::string{protekt::version()}.c_str(),
                       "protekt-launcher");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return no_window();
    }
    int code = 4;
    {
        const WindowPtr window{SDL_CreateWindow(
            "PROTEKT launcher", 1280, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY)};
        const RendererPtr renderer{window == nullptr ? nullptr
                                                     : SDL_CreateRenderer(window.get(), nullptr)};
        if (renderer == nullptr) {
            code = no_window();
        } else {
            SDL_SetWindowMinimumSize(window.get(), 640, 360);
            code = Launcher{window.get(), renderer.get()}.run();
        }
    }
    SDL_Quit();
    return code;
}

} // namespace

int main(int argc, char** argv) {
    if (protekt::app::answer_version(argc, argv, std::cout)) {
        return 0;
    }
    const std::span<char*> words{argv, static_cast<std::size_t>(argc)};
    const Request request = read_words(words.subspan(std::min<std::size_t>(1, words.size())));
    if (request.help) {
        protekt::app::print_help(std::cout, kHelp);
        return 0;
    }
    if (!request.error.empty()) {
        std::cerr << kName << request.error << '\n';
        return 2;
    }
    if (request.print) {
        return print_command(request.choice);
    }
    if (request.missions) {
        return list_missions();
    }
    return request.gpus ? list_gpus() : open_window();
}
