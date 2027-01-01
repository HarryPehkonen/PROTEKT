// G194: hands and eyes for the launcher's window. Preloaded into the BUILT protekt-launcher by
// tests/test_launcher.cpp, it stands between the program and SDL: it types the keys of a script,
// and it reads the screen back as text, because every letter the launcher draws is one
// SDL_RenderTexture of one cell of its font. The launcher has no part in it and no switch for it.
//
// PROTEKT_SHIM_KEYS is the script, steps apart by `;`:
//   up down left right tab enter esc, or one character: that key, once
//   wait:MS       so long
//   until:TEXT    until TEXT is on the screen (after 20 s it goes on: the test sees what is there)
//   show          the next frame, as text, to the file PROTEKT_SHIM_SCREEN
// At the end it writes `longest frame MS` there and closes the window.
#include <SDL3/SDL.h>

#include <dlfcn.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

long ms_since(Clock::time_point then) {
    return static_cast<long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - then).count());
}

std::string setting(const char* name) {
    const char* text = std::getenv(name); // NOLINT(concurrency-mt-unsafe): one thread
    return text == nullptr ? "" : text;
}

/// SDL's own function of that name.
template <typename Function> Function* real(const char* name) {
    return std::bit_cast<Function*>(dlsym(RTLD_NEXT, name));
}

struct Letter {
    int x;
    int width;
    char letter;
};

class Shim {
public:
    Shim() : screen_{setting("PROTEKT_SHIM_SCREEN")} {
        std::istringstream in(setting("PROTEKT_SHIM_KEYS"));
        for (std::string step; std::getline(in, step, ';');) {
            steps_.push_back(step);
        }
    }

    /// The next key of the script, at most one a frame; the end of it is the window's close.
    std::optional<SDL_Event> next() {
        if (typed_ || frames_ == 0) {
            return {};
        }
        while (at_ < steps_.size()) {
            const std::string& step = steps_.at(at_);
            if (step == "show") {
                if (!shown_) {
                    show_ = true;
                    return {};
                }
                shown_ = false;
            } else if (step.starts_with("wait:")) {
                if (ms_since(since_) < std::stol(step.substr(5))) {
                    return {};
                }
            } else if (step.starts_with("until:")) {
                constexpr long kPatienceMs = 20'000;
                if (text_.find(step.substr(6)) == std::string::npos
                    && ms_since(since_) < kPatienceMs) {
                    return {};
                }
            } else {
                advance();
                SDL_Event event{};
                event.type = SDL_EVENT_KEY_DOWN;
                event.key.key = key(step);
                event.key.down = true;
                return event;
            }
            advance();
        }
        if (over_) {
            return {};
        }
        over_ = true;
        screen_ << "longest frame " << longest_ << '\n' << std::flush;
        SDL_Event event{};
        event.type = SDL_EVENT_QUIT;
        return event;
    }

    void drew(const SDL_FRect& from, const SDL_FRect& to) {
        const int glyph = static_cast<int>(from.x) / static_cast<int>(from.w);
        rows_[static_cast<int>(to.y)].push_back(
            {static_cast<int>(to.x), static_cast<int>(to.w), static_cast<char>(' ' + glyph)});
    }

    void presented() {
        if (frames_++ > 0) {
            longest_ = std::max(longest_, ms_since(last_));
        }
        last_ = Clock::now();
        typed_ = false;
        text_.clear();
        for (auto& [y, letters] : rows_) {
            std::ranges::stable_sort(letters, {}, &Letter::x);
            int end = letters.front().x;
            for (const Letter& one : letters) {
                const int spaces = one.width > 0 ? (one.x - end) / one.width : 0;
                text_.append(static_cast<std::size_t>(std::clamp(spaces, 0, 4)), ' ');
                text_ += one.letter;
                end = one.x + one.width;
            }
            text_ += '\n';
        }
        rows_.clear();
        if (show_) {
            screen_ << text_ << "========\n" << std::flush;
            show_ = false;
            shown_ = true;
        }
    }

private:
    void advance() {
        ++at_;
        since_ = Clock::now();
        typed_ = true;
    }

    static SDL_Keycode key(std::string_view name) {
        static const std::map<std::string_view, SDL_Keycode> named{
            {"up", SDLK_UP},   {"down", SDLK_DOWN},    {"left", SDLK_LEFT}, {"right", SDLK_RIGHT},
            {"tab", SDLK_TAB}, {"enter", SDLK_RETURN}, {"esc", SDLK_ESCAPE}};
        const auto found = named.find(name);
        return found != named.end() ? found->second : static_cast<SDL_Keycode>(name.front());
    }

    std::vector<std::string> steps_{};
    std::ofstream screen_;
    std::size_t at_ = 0;
    Clock::time_point since_ = Clock::now();
    Clock::time_point last_ = Clock::now();
    long longest_ = 0;
    long frames_ = 0;
    bool typed_ = false;
    bool show_ = false;
    bool shown_ = false;
    bool over_ = false;
    std::map<int, std::vector<Letter>> rows_{};
    std::string text_{};
};

Shim& shim() {
    static Shim one;
    return one;
}

} // namespace

extern "C" {

bool SDL_PollEvent(SDL_Event* event) {
    static auto* const poll = real<bool(SDL_Event*)>("SDL_PollEvent");
    if (const std::optional<SDL_Event> typed = shim().next(); typed.has_value()) {
        *event = *typed;
        return true;
    }
    return poll(event);
}

bool SDL_RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture, const SDL_FRect* srcrect,
                       const SDL_FRect* dstrect) {
    static auto* const render
        = real<bool(SDL_Renderer*, SDL_Texture*, const SDL_FRect*, const SDL_FRect*)>(
            "SDL_RenderTexture");
    if (srcrect != nullptr && dstrect != nullptr) {
        shim().drew(*srcrect, *dstrect);
    }
    return render(renderer, texture, srcrect, dstrect);
}

bool SDL_RenderPresent(SDL_Renderer* renderer) {
    static auto* const present = real<bool(SDL_Renderer*)>("SDL_RenderPresent");
    shim().presented();
    return present(renderer);
}

} // extern "C"
