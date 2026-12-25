#pragma once

#include <cstdint>
#include <vector>

/// What the window collected since the last frame, in a form that knows nothing about the window.
///
/// This header is the seam. `render::Window` fills it from SDL, `app::run_game` consumes it, and
/// neither has to know about the other -- which is what lets the picking and the selection be
/// tested on a machine with no display at all.
namespace protekt::input {

/// MouseButton and the key scancodes below are the whole vocabulary of input. What each one DOES is
/// decided in three places -- `bindings.hpp` folds the movement keys, `game/session.cpp` gives held
/// keys a throttle, and `game/interaction.cpp` takes the clicks -- and the table a player reads is
/// README.md, "How to play".
enum class MouseButton : std::uint8_t { Left, Right, Middle };

/// SDL3 scancodes for the keys the game acts on. Named here so the game layer and its tests agree
/// about a key without either of them including SDL (these are USB HID usage codes, which is what
/// SDL scancodes are).
inline constexpr std::int32_t kKey1 = 30; ///< "1"; "2".."9" follow, 31-38
inline constexpr std::int32_t kKey0 = 39; ///< "0"; it follows "9" in the HID table
inline constexpr std::int32_t kKeyG = 10;
/// I: THE INSPECT KEY (G118) -- freezes the battle and frees the camera, but only when `--inspect`
/// armed it. Chosen because nothing else has it: not a movement key (WASD, Q, E), not a command
/// letter (G N P R T V L M), and not near W A S D E, so it is not pressed by accident in a fight.
inline constexpr std::int32_t kKeyI = 12;
/// L: THE HEADLIGHTS' SWITCH (G68). His own lamps with nothing selected, the selection's with one.
inline constexpr std::int32_t kKeyL = 15;
inline constexpr std::int32_t kKeyM = 16;
inline constexpr std::int32_t kKeyN = 17;
/// P: THE DUMP (G23) -- the whole situation written to a file that replays, at any moment of a
/// battle. Chosen because nothing else has it: not a movement key, not a letter the menus answer,
/// not `O` (kept for objectives), and away from W A S D E so it is not pressed by accident.
inline constexpr std::int32_t kKeyP = 19;
inline constexpr std::int32_t kKeyQ = 20;
/// R: BZ2's key for the radar's map view. (O is BZ2's OBJECTIVES key, so it is deliberately
/// unbound until objectives exist -- it must not quietly keep opening the map.)
inline constexpr std::int32_t kKeyR = 21;
inline constexpr std::int32_t kKeyT = 23;
inline constexpr std::int32_t kKeyEscape = 41;
inline constexpr std::int32_t kKeyTab = 43;
/// The two shift keys. Shift is a key event of its own as well as a flag on the others, because a
/// batch build begins when shift is RELEASED and only the release event says so.
inline constexpr std::int32_t kKeyLShift = 225;
inline constexpr std::int32_t kKeyRShift = 229;
inline constexpr std::int32_t kKeySpace = 44;
/// The key left of "1" on a US board (grave / `~`): the command row's `~` cell, the nav menu.
inline constexpr std::int32_t kKeyGrave = 53;
inline constexpr std::int32_t kKeyEnter = 40;
/// F1..F10 select the command row's vehicle groups: F1 is group 1, F10 is group 10. F2..F10 follow
/// F1 in the HID table (59-67), and F11 (68) stays the full-screen key.
inline constexpr std::int32_t kKeyF1 = 58;
inline constexpr std::int32_t kKeyF11 = 68;
/// F12: the EDIT MODE's door (G21) -- from a battle on a map file into the editor, and from the
/// editor (saving first) back into a fresh battle on what was saved.
inline constexpr std::int32_t kKeyF12 = 69;
/// `[` and `]`: the edit mode's brush radius, down and up.
inline constexpr std::int32_t kKeyLeftBracket = 47;
inline constexpr std::int32_t kKeyRightBracket = 48;
/// `-` and `=` (the `+` key): the brush radius too, since the HUD font can draw `-` and `+` and not
/// a bracket.
inline constexpr std::int32_t kKeyMinus = 45;
inline constexpr std::int32_t kKeyEquals = 46;
/// The two control keys, as key events of their own: the edit mode's wheel reads Ctrl as held.
inline constexpr std::int32_t kKeyLCtrl = 224;
inline constexpr std::int32_t kKeyRCtrl = 228;

struct Click {
    int x{}; ///< pixels from the left of the framebuffer
    int y{}; ///< pixels from the TOP of the framebuffer
    MouseButton button{MouseButton::Left};
    bool pressed{};
    bool shift{}; ///< Shift was held: a click that adds to a selection rather than replacing it
    bool ctrl{};  ///< Ctrl was held: the edit mode's FINE step (G21); the battle ignores it
};

/// A physical key, by SDL scancode. Opaque here on purpose: this header must not include SDL, or
/// every test that touches input needs a display stack to compile.
struct KeyEvent {
    std::int32_t scancode{};
    bool pressed{};
    bool shift{}; ///< Shift was held: Shift-Tab cycles the other way
    bool ctrl{};  ///< Ctrl was held: Ctrl+Q quits, and nothing else uses it yet
    bool alt{};   ///< Alt was held, for Alt+Enter as a second way to ask for full screen
    /// The keyboard's own auto-repeat of a key still held down, not a new press (G159). Everything
    /// may ignore this but what must not take ONE long press for two: the edit mode's way out.
    bool repeat{};
};

struct InputFrame {
    std::vector<Click> clicks;
    std::vector<KeyEvent> keys;
    float mouse_dx{}; ///< relative motion this frame, pixels (positive = right)
    float mouse_dy{}; ///< relative motion this frame, pixels (positive = down)
    /// Mouse-wheel detents this frame, whole notches: positive is wheel-up (away from the user, as
    /// SDL reports `y`), negative wheel-down. A fractional scroll (a trackpad) is accumulated by
    /// the window until it makes a whole notch, so one notch is exactly one count here.
    int wheel{};
    /// Where the pointer is, in framebuffer pixels -- from the left, from the TOP -- and whether
    /// anything has ever said. A POSITION, not an event, so `clear()` leaves it alone: a frame with
    /// no mouse event must not forget where the pointer is. It is false for a run that has no
    /// pointer at all, which is how a headless or `--autodrive` frame stays byte-identical to what
    /// it drew before there was anything to draw here.
    int cursor_x{};
    int cursor_y{};
    bool cursor_known{};
    bool quit{};

    /// One SDL motion event's relative motion, in framebuffer pixels. The window calls this for
    /// EVERY event it pumps, and the frame's total is spent once: a flick delivered as several
    /// events between two frames turns the view by the same total as one event would (N17).
    void add_motion(float dx, float dy) noexcept {
        mouse_dx += dx;
        mouse_dy += dy;
    }

    void clear() noexcept {
        clicks.clear();
        keys.clear();
        mouse_dx = 0.0F;
        mouse_dy = 0.0F;
        wheel = 0;
        quit = false;
    }
};

} // namespace protekt::input
