#pragma once

#include <string>
#include <string_view>

namespace protekt {

/// The build's version, generated from project() VERSION in CMakeLists.txt — the only place
/// the number is written. Never hard-code a version anywhere else.
[[nodiscard]] std::string_view version() noexcept;

/// THE STAMP (G40): which commit this binary was built from, read by `cmake/stamp.cmake` on EVERY
/// build (never at configure time, which goes stale). `commit()` is the short hash, `commit_full()`
/// the whole one (both "unknown" outside a git checkout); `modified_files()` counts modified
/// TRACKED files, so untracked maps and dumps never make a build look edited, and is -1 when
/// unknown.
[[nodiscard]] std::string_view commit() noexcept;
[[nodiscard]] std::string_view commit_full() noexcept;
[[nodiscard]] int modified_files() noexcept;

/// How a commit and a count of modified tracked files read: `a1b2c3d, clean`,
/// `a1b2c3d, 1 file modified`, `a1b2c3d, 3 files modified`, or `unknown commit`. Pure, so the
/// wording is tested without a build.
[[nodiscard]] std::string format_stamp(std::string_view commit, int modified_files);

/// This build's stamp, and the line `--version` prints: `PROTEKT 0.1.0 -- a1b2c3d, clean`. The
/// stamp is provenance, not a cache key: two builds of one commit may differ, so compare the
/// NUMBER (`version()`), never the whole line.
[[nodiscard]] std::string build_stamp();
[[nodiscard]] std::string version_line();

/// The stamp as the HUD's font can draw it: that font has capitals, digits and `-` only, no comma,
/// so `A1B2C3D CLEAN` / `A1B2C3D 3 MODIFIED`.
[[nodiscard]] std::string screen_stamp();

} // namespace protekt
