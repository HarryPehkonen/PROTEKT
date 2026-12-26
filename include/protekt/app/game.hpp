#pragma once

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <span>
#include <string_view>

#include "protekt/game/radar.hpp"
#include "protekt/input/input.hpp"

namespace protekt::app {

/// How far the world view draws, in tiles about the camera: exactly as far as the tank's radar
/// reaches, and no further. You see what your radar sees; the reach cull and the pick rule
/// (`hidden_by_reach`, `outside_drawn_radius`) then decide the band at the edge -- and with these
/// two numbers equal, that band is the corners of the box, which is the only place the square view
/// and the round radar disagree. The fog ends at the meshed rim, so it follows this number and
/// needs none of its own.
///
/// It is not free. Measured on the Pi back to back at 320x180 (software renderer, 400 frames, one
/// run each): 24 tiles = 37.1 ms/frame (27 fps), 40 tiles = 56.0 ms/frame (18 fps), against the
/// sim's 30 fps lock at 33.3 ms. The cost grows with the meshed area, (2*radius+1)^2 tiles. 40 is
/// the game's number because it makes the radar reach the binding rule rather than the mesh;
/// dial it here if frame rate matters more. `SceneOptions::radius_tiles` keeps its own default
/// for tests and other callers.
inline constexpr int kWorldViewRadiusTiles = game::kRadarRadiusTiles;

///   protekt-game [--seed N] [--frames N] [--capture FILE.ppm] [--headless]
///                [--width N] [--height N] [--gpu NAME] [--ticks-per-frame N]
///                [--scenario FILE.toml|DIR [--watch-script]] [--log-spawns] [--mapfile FILE.map
///                [--edit]]
///
/// `--edit` starts in the EDIT MODE on the map (G21, `MapEditor`) instead of a battle; F12 is the
/// door between the two, and every flag is in docs/CLI.md.
///
/// The game loop. With `--headless` it renders each frame offscreen through `render::Renderer`
/// and needs no display; without it, through a real window and swapchain. The loop itself does
/// not care which, which is why this is testable on a machine with no GPU.
///
/// `--capture FILE` writes the last frame as a binary PPM. Defaults: seed 42, 600 frames,
/// 1280x720, one sim tick per frame. Exits 0 on success, 1 if a frame could not be produced,
/// 2 on a usage error, 4 when no renderer or window could be created (reason on `err`).
///
/// `--scenario FILE` plays the composition in a TOML file (see scenario_toml.hpp) instead of the
/// built-in one. There is no search path: with no flag the built-in is played, and a file that
/// cannot be read or parsed refuses to start (exit 2) with the parser's message on `err`.
///
/// `--scenario DIR` (G161) plays a mission directory: its `map.map` and its plan, exactly as
/// `--mapfile` and `--scenario FILE` play those two files (mission.hpp).
///
/// `--load FILE` (G149) plays on from a dump instead (load.hpp): it carries its own map, scenario
/// and seed, and one saved by another build warns on `err` and plays anyway.
int run_game_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

/// Hands put into a BATTLE's frame from outside (G150): called once a frame with the 0-based frame
/// number, after the window and the scripted flags filled `hands`, and before anything reads them.
/// A headless presenter has no hands and the flags can press only a few named keys, so this is how
/// a test plays the app's own loop -- with `--frames 0` on the clock a player has.
using HandsSource = std::function<void(std::uint32_t frame, input::InputFrame& hands)>;

/// The same game with `extra` hands in every battle frame; an empty source adds none.
int run_game_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err,
                 const HandsSource& extra);

} // namespace protekt::app
