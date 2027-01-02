# PROTEKT — build.
#
# Nothing game-specific lives here beyond the shape: a core library, a test binary, and the
# single-source version. Keep it that way; the gate reads project() VERSION and expects the
# generated header below.

cmake_minimum_required(VERSION 3.20)

project(PROTEKT VERSION 0.1.0 LANGUAGES CXX)

# ================================ version (one place) ================================
# project() VERSION above is the ONLY place the number is written. The gate's `version`
# stage compares it against $CI_BUILD_DIR/generated/version.hpp, which is why the file is
# generated one directory deep rather than into a project subdirectory: the gate's default
# CI_VERSION_HEADER expects exactly this path, so a fresh clone is green with no .ci.env.
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.hpp.in
    ${CMAKE_BINARY_DIR}/generated/version.hpp
    @ONLY
)

# ================================ build stamp (every build) ================================
# Which commit, and whether tracked files were modified. NOT a configure_file: that runs at
# configure time, so committing and rebuilding without reconfiguring would leave the previous
# commit in the binary. This target has no output file, so it is always out of date and runs
# on every build; cmake/stamp.cmake rewrites the header only when its text changed. Only
# src/version.cpp includes it, so a moved stamp recompiles one file and relinks.
add_custom_target(protekt_stamp
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DOUT=${CMAKE_BINARY_DIR}/generated/build_stamp.hpp
            -P ${CMAKE_SOURCE_DIR}/cmake/stamp.cmake
    BYPRODUCTS ${CMAKE_BINARY_DIR}/generated/build_stamp.hpp
    COMMENT "build stamp"
    VERBATIM
)
# And once at configure time so the file exists for IDEs and the first configure.
execute_process(COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
                        -DOUT=${CMAKE_BINARY_DIR}/generated/build_stamp.hpp
                        -P ${CMAKE_SOURCE_DIR}/cmake/stamp.cmake)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# An unset build type silently compiles at -O0; default to Release for a game.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT CMAKE_EXPORT_COMPILE_COMMANDS AND CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # clang-tidy reads build/compile_commands.json
endif()

# Warnings every first-party target carries. A warning is a build failure
# (CODING_STANDARDS.md rule 1); the gate also counts `warning:` lines in targets this
# does not reach.
function(protekt_warnings target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
endfunction()

# ================================ core ================================
add_library(protekt_core STATIC
    src/version.cpp
    src/math/math.cpp
    src/rng.cpp
    src/world/world.cpp
    src/world/sample.cpp
    src/world/ground.cpp
    src/sim/fixed.cpp
    src/sim/sim.cpp
    src/sim/projectile.cpp
    src/sim/scrap.cpp
    src/sim/pool.cpp
    src/sim/scenario.cpp
    src/sim/replay.cpp
    src/sim/observer.cpp
    src/sim/sight.cpp
    src/sim/trace.cpp
    src/sim/step_aside.cpp
    src/ai/scripted_commander.cpp
    src/ai/situations.cpp
    src/ai/manager.cpp
    src/ai/utility.cpp
)
target_include_directories(protekt_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR}/generated
)
add_dependencies(protekt_core protekt_stamp)  # the stamp is rewritten before version.cpp compiles
protekt_warnings(protekt_core)

# ================================ command ================================
# The human's side of the order interface: the selection and the verbs that turn a click into
# orders. Pure logic -- no window, no GPU, no clock -- so every part of it
# runs in the gate on a machine with no display.
add_library(protekt_cmd STATIC
    src/cmd/selection.cpp
    src/cmd/command.cpp
)
target_link_libraries(protekt_cmd PUBLIC protekt_core)
protekt_warnings(protekt_cmd)

# ================================ audio ================================
# Sound made of arithmetic: synthesis and mixing, pure functions of their arguments. It depends on
# nothing in the project (the sim does not know it exists, and it does not know the sim), so it
# is tested on a machine with no sound hardware like everything else.
add_library(protekt_audio STATIC
    src/audio/synth.cpp
    src/audio/mixer.cpp
)
target_include_directories(protekt_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
protekt_warnings(protekt_audio)

# ================================ game ================================
# The game's own logic -- the world as seen, and the player as a commander -- is PURE, has no
# window and no Vulkan in it, and is therefore tested on the gate box with everything else.
# The atlas manifest is committed data (assets/atlas_manifest.txt) and is compiled INTO the binary,
# like the shaders: the game reads no data file at run time, and a configure re-runs when it changes.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/assets/atlas_manifest.txt PROTEKT_ATLAS_MANIFEST_TEXT)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS assets/atlas_manifest.txt)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/atlas_manifest.hpp.in
    ${CMAKE_BINARY_DIR}/generated/atlas_manifest.hpp
    @ONLY
)
add_library(protekt_game STATIC
    src/game/aim.cpp
    src/game/assist.cpp
    src/game/attack_aim.cpp
    src/game/atlas.cpp
    src/game/climate.cpp
    src/game/time_of_day.cpp
    src/game/site_ground.cpp
    src/game/blocked_ground.cpp
    src/game/deploy_aim.cpp
    src/game/repair_aim.cpp
    src/game/go_here_aim.cpp
    src/game/png.cpp
    src/game/scene.cpp
    src/game/scenery.cpp
    src/game/terrain_bake.cpp
    src/game/player.cpp
    src/game/pick.cpp
    src/game/interaction.cpp
    src/game/session.cpp
    src/game/navigate.cpp
    src/game/radar.cpp
    src/game/store_gauge.cpp
    src/game/stats.cpp
    src/game/nav_marks.cpp
    src/game/cap_notice.cpp
    src/game/info_panel.cpp
    src/game/site_sweep.cpp
    src/game/row.cpp
    src/game/kind_icon.cpp
    src/game/vehicle_shape.cpp
    src/game/menu.cpp
    src/game/targets.cpp
    src/game/world_map.cpp
    src/game/sounds.cpp
    src/game/kick.cpp
    src/game/flashes.cpp
    src/game/shot_effects.cpp
    src/game/weapon.cpp
)
target_include_directories(protekt_game PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR}/generated
)
# stb (third_party/stb) is public domain / MIT and is vendored whole; SYSTEM keeps its warnings out
# of our -Werror, and only src/game/png.cpp includes it.
target_include_directories(protekt_game SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)
target_link_libraries(protekt_game PUBLIC protekt_core protekt_cmd protekt_audio)
protekt_warnings(protekt_game)
# ================================ render ================================
# Vulkan is OPTIONAL at build time: a machine with no loader or no shader compiler still builds
# the whole simulation, its tests, and both text CLIs. The renderer's own tests are then ABSENT
# rather than silently passing, and configure says so out loud.
#
# PROTEKT_ENABLE_RENDER=OFF is that same machine on purpose: Vulkan is not even looked for, so a box
# that has it can build what a box without it builds (`tools/ci.sh no-render`, G193).
option(PROTEKT_ENABLE_RENDER "Build the Vulkan renderer and the window when the machine can" ON)
if(PROTEKT_ENABLE_RENDER)
    find_package(Vulkan QUIET)
endif()
if(PROTEKT_ENABLE_RENDER AND NOT Vulkan_FOUND)
    # Fedora and its rebuilds ship the loader as libvulkan.so.1 with no `libvulkan.so` development
    # symlink and no vulkan.pc unless a -devel package is installed, so CMake's own finder gives up
    # on a machine that runs Vulkan perfectly well (measured on nobara-pc: headers present, loader
    # present, Vulkan_FOUND false). Look for the versioned loader directly instead of making the
    # owner of the machine install a package to satisfy a finder.
    find_path(PROTEKT_VULKAN_INCLUDE_DIR NAMES vulkan/vulkan.h)
    set(PROTEKT_VULKAN_LOADER "")
    foreach(candidate /usr/lib64/libvulkan.so.1 /usr/lib/libvulkan.so.1
                      /usr/lib/x86_64-linux-gnu/libvulkan.so.1)
        if(PROTEKT_VULKAN_LOADER STREQUAL "" AND EXISTS ${candidate})
            set(PROTEKT_VULKAN_LOADER ${candidate})
        endif()
    endforeach()
    if(PROTEKT_VULKAN_INCLUDE_DIR AND PROTEKT_VULKAN_LOADER)
        set(Vulkan_FOUND TRUE)
        set(Vulkan_INCLUDE_DIRS ${PROTEKT_VULKAN_INCLUDE_DIR})
        set(Vulkan_LIBRARIES ${PROTEKT_VULKAN_LOADER})
        if(NOT TARGET Vulkan::Vulkan)
            add_library(Vulkan::Vulkan UNKNOWN IMPORTED)
            set_target_properties(Vulkan::Vulkan PROPERTIES
                IMPORTED_LOCATION ${PROTEKT_VULKAN_LOADER}
                INTERFACE_INCLUDE_DIRECTORIES ${PROTEKT_VULKAN_INCLUDE_DIR})
        endif()
        message(STATUS "PROTEKT: Vulkan found by hand (${PROTEKT_VULKAN_LOADER}) -- the loader has no .so development symlink here")
    endif()
endif()
find_program(GLSLANG_VALIDATOR glslangValidator)
# SDL3 is for the window and the keyboard, nothing else. No window without it, and the game still
# builds and runs headless.
find_package(SDL3 QUIET)
if(NOT SDL3_FOUND)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL3 IMPORTED_TARGET sdl3)
    endif()
endif()
if(PROTEKT_ENABLE_RENDER AND Vulkan_FOUND AND GLSLANG_VALIDATOR)
    set(PROTEKT_RENDER ON)
elseif(NOT PROTEKT_ENABLE_RENDER)
    set(PROTEKT_RENDER OFF)
    message(STATUS "PROTEKT: renderer DISABLED (PROTEKT_ENABLE_RENDER=OFF)")
else()
    set(PROTEKT_RENDER OFF)
    message(STATUS "PROTEKT: renderer DISABLED (Vulkan_FOUND=${Vulkan_FOUND}, glslangValidator=${GLSLANG_VALIDATOR})")
endif()

if(PROTEKT_RENDER AND (SDL3_FOUND OR TARGET PkgConfig::SDL3))
    set(PROTEKT_WINDOW ON)
else()
    set(PROTEKT_WINDOW OFF)
    message(STATUS "PROTEKT: window DISABLED (SDL3 ${SDL3_FOUND}); the game runs --headless only")
endif()

if(PROTEKT_RENDER)
    set(PROTEKT_SHADER_DIR ${CMAKE_BINARY_DIR}/generated/shaders)
    # Shaders are compiled to SPIR-V headers at build time and linked in, so the binary needs no
    # data files beside it and cannot pick up a stale .spv from somebody's home directory.
    set(PROTEKT_SHADERS scene_vert scene_frag scenery_vert post_vert post_frag)
    set(PROTEKT_SHADER_HEADERS "")
    foreach(shader IN LISTS PROTEKT_SHADERS)
        # scene_vert -> shaders/scene.vert, scene_vert.h, array scene_vert_spv
        string(REPLACE "_" "." source ${shader})
        list(APPEND PROTEKT_SHADER_HEADERS ${PROTEKT_SHADER_DIR}/${shader}.h)
        add_custom_command(
            OUTPUT ${PROTEKT_SHADER_DIR}/${shader}.h
            COMMAND ${CMAKE_COMMAND} -E make_directory ${PROTEKT_SHADER_DIR}
            COMMAND ${GLSLANG_VALIDATOR} -V --target-env vulkan1.2 --vn ${shader}_spv
                    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${source} -o ${PROTEKT_SHADER_DIR}/${shader}.h
            DEPENDS shaders/${source}
            COMMENT "Compiling shaders/${source} to SPIR-V")
    endforeach()
    add_custom_target(protekt_shaders DEPENDS ${PROTEKT_SHADER_HEADERS})

    set(PROTEKT_RENDER_SOURCES
        src/render/renderer.cpp
        src/render/swapchain.cpp
        src/render/vulkan_report.cpp
        src/render/icd.cpp
    )
    if(PROTEKT_WINDOW)
        list(APPEND PROTEKT_RENDER_SOURCES src/render/window.cpp)
    endif()
    add_library(protekt_render STATIC ${PROTEKT_RENDER_SOURCES})
    target_include_directories(protekt_render PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/generated
        ${PROTEKT_SHADER_DIR}
    )
    target_link_libraries(protekt_render PUBLIC protekt_core Vulkan::Vulkan)
    if(PROTEKT_WINDOW)
        if(SDL3_FOUND)
            target_link_libraries(protekt_render PUBLIC SDL3::SDL3)
        else()
            target_link_libraries(protekt_render PUBLIC PkgConfig::SDL3)
        endif()
        target_compile_definitions(protekt_render PUBLIC PROTEKT_HAVE_WINDOW=1)
    endif()
    protekt_warnings(protekt_render)
    add_dependencies(protekt_render protekt_shaders)
endif()

# ================================ app ================================
# The top of the graph: the command-line front ends' shared code, the game loop and the audio
# device. It is the ONLY library that may see the window and the renderer; nothing below it links
# protekt_render or sees PROTEKT_HAVE_WINDOW. Defined AFTER the render section because
# PROTEKT_WINDOW is computed there -- wiring it earlier made the condition always false and silently
# built a binary with no window in it, which `nm` showed.
set(PROTEKT_APP_SOURCES src/app/cli.cpp src/app/cli_schema.cpp src/app/dump.cpp src/app/load.cpp src/app/think_along.cpp src/app/side_manager.cpp src/app/script_reload.cpp src/app/situation_report.cpp src/app/scenario_toml.cpp src/app/mission.cpp src/app/mission_text.cpp src/app/doctrine.cpp src/app/objectives.cpp src/app/map_file.cpp src/app/map_edit.cpp src/app/fly_camera.cpp src/app/inspect.cpp src/app/afterlife.cpp src/app/order_gate.cpp src/app/watch.cpp src/app/map_editor.cpp src/app/map_draw.cpp src/app/audio.cpp src/app/audio_pipeline.cpp src/app/player_view.cpp src/app/game_presenter.cpp src/app/slow_frame.cpp src/app/game.cpp)
if(PROTEKT_RENDER)
    list(APPEND PROTEKT_APP_SOURCES src/app/render.cpp)
endif()
add_library(protekt_app STATIC ${PROTEKT_APP_SOURCES})
target_link_libraries(protekt_app PUBLIC protekt_game protekt_cmd protekt_audio)
protekt_warnings(protekt_app)
# The sound device is SDL3's, and independent of the window: a build with SDL but no Vulkan can
# still be heard. Without SDL the device is a stub that says so and the game is silent. The
# sound code lives in protekt_app, so the link belongs there: protekt_game itself has no
# SDL include and stays headless.
if(SDL3_FOUND OR TARGET PkgConfig::SDL3)
    if(SDL3_FOUND)
        target_link_libraries(protekt_app PUBLIC SDL3::SDL3)
    else()
        target_link_libraries(protekt_app PUBLIC PkgConfig::SDL3)
    endif()
    target_compile_definitions(protekt_app PUBLIC PROTEKT_HAVE_SDL_AUDIO=1)
endif()
if(PROTEKT_RENDER)
    target_link_libraries(protekt_app PUBLIC protekt_render)
    target_compile_definitions(protekt_app PRIVATE PROTEKT_HAVE_VULKAN=1)
endif()
if(PROTEKT_WINDOW)
    # game.cpp drives a window when there is one, so every target that compiles it must see the
    # same define; they all get it by linking protekt_app.
    target_compile_definitions(protekt_app PUBLIC PROTEKT_HAVE_WINDOW=1)
endif()

# ================================ launcher ================================
# G191: a window that composes a protekt-game command line. SDL3 AND NOTHING ELSE: it must come up on
# the machine whose Vulkan does not, so it links no protekt library at all and compiles the four
# small sources it shares (the version stamp, the seeded generator, a mission's prose, and G197's table of
# flags) itself. It learns missions and devices by RUNNING protekt-map and protekt-game. tests/test_launcher.cpp holds it to that.
if(SDL3_FOUND OR TARGET PkgConfig::SDL3)
    add_executable(protekt-launcher src/launcher/main.cpp src/app/cli_schema.cpp src/app/mission_text.cpp src/version.cpp src/rng.cpp)
    target_include_directories(protekt-launcher PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/generated
    )
    if(SDL3_FOUND)
        target_link_libraries(protekt-launcher PRIVATE SDL3::SDL3)
    else()
        target_link_libraries(protekt-launcher PRIVATE PkgConfig::SDL3)
    endif()
    add_dependencies(protekt-launcher protekt_stamp)
    protekt_warnings(protekt-launcher)
endif()

# ================================ tests ================================
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    enable_testing()
    find_package(GTest REQUIRED)

    add_executable(protekt_tests
        tests/test_version.cpp
        tests/test_stamp_screen.cpp
        tests/test_rng.cpp
        tests/test_world.cpp
        tests/test_world_sample.cpp
        tests/test_world_wide.cpp
        tests/test_fixed.cpp
        tests/test_math.cpp
        tests/test_aim.cpp
        tests/test_steering.cpp
        tests/test_focus_fire.cpp
        tests/test_follow.cpp
        tests/test_shove.cpp
        tests/test_kick.cpp
        tests/test_slope.cpp
        tests/test_slope_drive.cpp
        tests/test_press.cpp
        tests/test_gravity.cpp
        tests/test_arc.cpp
        tests/test_boost.cpp
        tests/test_ramp.cpp
        tests/test_service_repair.cpp
        tests/test_platform.cpp
        tests/test_service_bay_mends.cpp
        tests/test_repair_aim.cpp
        tests/test_repair_cone.cpp
        tests/test_repair_beam.cpp
        tests/test_particles.cpp
        tests/test_motes.cpp
        tests/test_repair_order.cpp
        tests/test_repair_keeps_working.cpp
        tests/test_repair_offer.cpp
        tests/test_follow_anything.cpp
        tests/test_repair_list.cpp
        tests/test_repair_list_parts.cpp
        tests/test_construct_panel.cpp
        tests/test_construct_needs.cpp
        tests/test_power_reach.cpp
        tests/test_alien_construct.cpp
        tests/test_alien_buildings.cpp
        tests/test_power.cpp
        tests/test_build_site.cpp
        tests/test_one_site.cpp
        tests/test_builder_busy.cpp
        tests/test_building_scale.cpp tests/test_building_cache.cpp tests/test_terrain_bake.cpp
        tests/test_vehicle_cache.cpp
        tests/test_placement_ghost.cpp
        tests/test_placement_anchor.cpp
        tests/test_buildings.cpp
        tests/test_gun_tower.cpp
        tests/test_power_lung.cpp
        tests/test_unit_list.cpp
        tests/test_list_look.cpp
        tests/test_nav_list.cpp
        tests/test_firing_spot.cpp
        tests/test_friend_lane.cpp
        tests/test_recycler_list.cpp
        tests/test_shift_batch.cpp
        tests/test_mount.cpp
        tests/test_spec.cpp
        tests/test_walker_fights.cpp
        tests/test_mortar.cpp
        tests/test_mortar_bike.cpp
        tests/test_bouncer.cpp
        tests/test_bouncer_rest_marks.cpp
        tests/test_bouncer_weapon.cpp
        tests/test_shotgun.cpp
        tests/test_rocket_weapon.cpp
        tests/test_mounts.cpp
        tests/test_weapon_range.cpp
        tests/test_manual_fire.cpp
        tests/test_roster.cpp
        tests/test_hover_drive.cpp
        tests/test_friendly_fire.cpp
        tests/test_fire_beat.cpp
        tests/test_lob_ground.cpp
        tests/test_hold_fire.cpp
        tests/test_building_cover.cpp
        tests/test_drawn_shape.cpp
        tests/test_deploy_clear.cpp
        tests/test_deploy_overlap.cpp
        tests/test_deploy_retry.cpp
        tests/test_recycler_solid.cpp
        tests/test_recycler_every_form.cpp
        tests/test_deployed_scavenger.cpp
        tests/test_recycle_trickle.cpp
        tests/test_solid_mask.cpp
        tests/test_volume.cpp
        tests/test_vehicle_height.cpp
        tests/test_body_radius.cpp
        tests/test_walled_in.cpp
        tests/test_bomber_flies.cpp
        tests/test_sim.cpp
        tests/test_footprint.cpp
        tests/test_driven.cpp
        tests/test_idle_guns.cpp
        tests/test_target_choice.cpp
        tests/test_stance.cpp
        tests/test_unarmed_stance.cpp
        tests/test_turret_stands.cpp
        tests/test_worker_stance.cpp
        tests/test_worker_defend.cpp
        tests/test_worker_placed.cpp
        tests/test_run_to_safety.cpp
        tests/test_return_leg.cpp
        tests/test_projectile.cpp
        tests/test_scrap.cpp
        tests/test_recycle.cpp
        tests/test_scavenger.cpp
        tests/test_pools.cpp
        tests/test_auto_deploy.cpp
        tests/test_arrival.cpp
        tests/test_store_gauge.cpp
        tests/test_pool_vent.cpp
        tests/test_pool_balance.cpp
        tests/test_turret_deploy.cpp
        tests/test_turret_spacing.cpp
        tests/test_deploy_on_vehicle.cpp
        tests/test_site_sweep.cpp
        tests/test_door_sweep.cpp
        tests/test_turret_commands.cpp
        tests/test_stance_menu.cpp
        tests/test_command_row.cpp
        tests/test_tilde_step.cpp
        tests/test_faction_look.cpp
        tests/test_alien_kit.cpp
        tests/test_harvester_gait.cpp
        tests/test_walker_gait.cpp
        tests/test_ai_aim.cpp
        tests/test_turret_acquire.cpp
        tests/test_scenario.cpp
        tests/test_scenario_data.cpp
        tests/test_script.cpp
        tests/test_scenario_template.cpp
        tests/test_scrap_piles.cpp
        tests/test_side_groups.cpp
        tests/test_script_economy.cpp
        tests/test_script_economy_keep.cpp
        tests/test_script_maintain.cpp
        tests/test_unit_cap.cpp
        tests/test_cap_notice.cpp
        tests/test_script_trace.cpp
        tests/test_script_when.cpp
        tests/test_script_attacked.cpp
        tests/test_script_alphabet.cpp
        tests/test_script_holds.cpp
        tests/test_script_layouts.cpp
        tests/test_script_frames.cpp
        tests/test_script_sides.cpp
        tests/test_enemy_relative.cpp
        tests/test_watch.cpp
        tests/test_both_sides.cpp
        tests/test_mission.cpp
        tests/test_objectives.cpp
        tests/test_inspect.cpp
        tests/test_info_panel.cpp
        tests/test_afterlife.cpp
        tests/test_situation_report.cpp
        tests/test_situations.cpp
        tests/test_manager.cpp
        tests/test_managed_battle.cpp
        tests/test_contest_mission.cpp
        tests/test_deploy_pairs.cpp
        tests/test_replay.cpp
        tests/test_observer.cpp
        tests/test_sight.cpp
        tests/test_fog_default.cpp
        tests/test_scout.cpp
        tests/test_reveal.cpp
        tests/test_search.cpp
        tests/test_commander.cpp
        tests/test_cli.cpp
        tests/test_help.cpp
        tests/test_cli_schema.cpp
        tests/test_args.cpp
        tests/test_fuzz_entry.cpp
        fuzz/replay_entry.cpp
    )
    target_link_libraries(protekt_tests PRIVATE protekt_core GTest::gtest_main)
    protekt_warnings(protekt_tests)
    target_compile_definitions(protekt_tests
        PRIVATE PROTEKT_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/replay"
                PROTEKT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_sources(protekt_tests PRIVATE tests/test_scene.cpp tests/test_vehicle_shape.cpp tests/test_radar.cpp tests/test_player.cpp
                                        tests/test_game_cli.cpp tests/test_selection.cpp
                                        tests/test_command.cpp
                                        tests/test_pick.cpp tests/test_input.cpp
                                        tests/test_interaction.cpp tests/test_bindings.cpp
                                        tests/test_weapon_lineup.cpp
                                        tests/test_session.cpp tests/test_navigate.cpp
                                        tests/test_utility.cpp tests/test_time_accumulator.cpp
                                        tests/test_audio_pipeline.cpp tests/test_statistics.cpp tests/test_wake_log.cpp tests/test_m5.cpp tests/test_nav_marks.cpp tests/test_send_to_mark.cpp tests/test_row_slots.cpp tests/test_vehicle_tilt.cpp tests/test_row_move.cpp tests/test_row_start.cpp tests/test_row_roster.cpp tests/test_targets.cpp tests/test_world_map.cpp tests/test_player_view.cpp tests/test_eye_and_cursor.cpp tests/test_maneuvers.cpp tests/test_view_tilt.cpp tests/test_game_presenter.cpp
                                        tests/test_menu.cpp tests/test_utility_battle.cpp tests/test_building_keys.cpp tests/test_assist.cpp tests/test_point_readout.cpp tests/test_attack_offer.cpp tests/test_go_here.cpp
                                        tests/test_layering.cpp
                                        tests/test_navigation.cpp tests/test_routing.cpp tests/test_go_around.cpp tests/test_step_aside.cpp tests/test_scavenger_stuck.cpp tests/test_emergency_reach.cpp tests/test_shove_goal.cpp tests/test_detour_budget.cpp tests/test_plan_cache.cpp
                                        tests/test_synth.cpp tests/test_mixer.cpp tests/test_weld.cpp
                                        tests/test_sounds.cpp tests/test_audio_out.cpp tests/test_audio_burst.cpp
                                        tests/test_pixels.cpp tests/test_atlas.cpp
                                        tests/test_atlas_files.cpp tests/test_ground_look.cpp tests/test_ground_variants.cpp tests/test_site_ground.cpp tests/test_blocked_ground.cpp tests/test_map_shapes.cpp
                                        tests/test_scenery.cpp tests/test_map_cli.cpp tests/test_ask_binary.cpp tests/test_map_file.cpp tests/test_map_round_trip.cpp tests/test_map_edit.cpp tests/test_map_editor.cpp tests/test_world_ground.cpp
                                        tests/test_fog.cpp tests/test_climate.cpp tests/test_time_of_day.cpp tests/test_headlights.cpp tests/test_flashes.cpp tests/test_shot_effects.cpp tests/test_dump.cpp tests/test_load_dump.cpp tests/test_slow_frame.cpp tests/test_trace.cpp tests/test_ledge.cpp tests/test_stall.cpp tests/test_stale_route.cpp tests/test_held_move.cpp tests/test_build_gives_up.cpp tests/test_one_seed_one_map.cpp tests/test_script_reload.cpp tests/test_plan_swap.cpp tests/test_task_groups.cpp
                                        tests/test_fuzz_dump.cpp fuzz/dump_entry.cpp)
    target_link_libraries(protekt_tests PRIVATE protekt_app)
    if(PROTEKT_RENDER)
        target_sources(protekt_tests PRIVATE tests/test_render.cpp tests/test_vulkan_refusal.cpp tests/test_gpu_icd.cpp)
        target_link_libraries(protekt_tests PRIVATE protekt_render)
        target_compile_definitions(protekt_tests PRIVATE PROTEKT_HAVE_VULKAN=1)
        add_dependencies(protekt_tests protekt_shaders)
    endif()
    if(PROTEKT_WINDOW)
        # G182: the window over SDL's offscreen driver -- a real swapchain with no display.
        target_sources(protekt_tests PRIVATE tests/test_window.cpp)
    endif()

    # G41: ONE gtest binary is one process, so a 4-core machine ran the ~3 300-test suite on one
    # core (about an hour in Debug; the hundred whole-battle tests are 94% of it). It is split into
    # PROTEKT_TEST_SHARDS ctest tests, each running every Nth test of the SAME binary (gtest's own
    # sharding), so `ctest -j` uses the cores. No test is dropped: shard i runs exactly the tests
    # whose index % N == i, and every test is in exactly one shard. Each shard gets its own TMPDIR
    # (several tests write a fixed file name in the temp directory) and its own XML report
    # (build/gtest-shard-<i>.xml, which tools/ci.sh reads to count skips). 1 = the old single test.
    cmake_host_system_information(RESULT protekt_cores QUERY NUMBER_OF_LOGICAL_CORES)
    if(protekt_cores GREATER 4)
        set(protekt_cores 4)
    endif()
    set(PROTEKT_TEST_SHARDS ${protekt_cores} CACHE STRING "ctest shards of protekt_tests (1 = unsharded)")
    if(PROTEKT_TEST_SHARDS GREATER 1)
        math(EXPR protekt_last_shard "${PROTEKT_TEST_SHARDS} - 1")
        foreach(shard RANGE 0 ${protekt_last_shard})
            set(shard_tmp ${CMAKE_BINARY_DIR}/test-tmp/shard-${shard})
            file(MAKE_DIRECTORY ${shard_tmp})
            add_test(NAME protekt_tests_shard_${shard}
                COMMAND ${CMAKE_COMMAND} -E env TMPDIR=${shard_tmp}
                    GTEST_TOTAL_SHARDS=${PROTEKT_TEST_SHARDS} GTEST_SHARD_INDEX=${shard}
                    GTEST_OUTPUT=xml:${CMAKE_BINARY_DIR}/gtest-shard-${shard}.xml
                    $<TARGET_FILE:protekt_tests>)
        endforeach()
    else()
        add_test(NAME protekt_tests COMMAND protekt_tests)
    endif()

    # The slice queue (tools/queue.sh) and its runner: a shell tool, so a shell witness.
    add_test(NAME queue_tests COMMAND ${CMAKE_SOURCE_DIR}/tools/queue_test.sh)
    # The gate's tsan verdict: whose race is it (G46).
    add_test(NAME tsan_verdict_tests COMMAND ${CMAKE_SOURCE_DIR}/tools/tsan_verdict_test.sh)

    # The map CLI exists so that determinism can be checked ACROSS processes, which no unit
    # test can do: run it twice with the same seed and the bytes must match.
    add_executable(protekt-map src/app/map_cli.cpp)
    target_link_libraries(protekt-map PRIVATE protekt_app)
    protekt_warnings(protekt-map)
    add_dependencies(protekt_tests protekt-map)
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_MAP="$<TARGET_FILE:protekt-map>")
    # G28: the help tests run every binary and read every parser's source, so each is built first.
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
                              PROTEKT_STAMP_SCRIPT="${CMAKE_SOURCE_DIR}/cmake/stamp.cmake")

    # The sim CLI: the same battle the tests run, printed for a human.
    add_executable(protekt-sim src/app/sim_cli.cpp)
    target_link_libraries(protekt-sim PRIVATE protekt_app)
    protekt_warnings(protekt-sim)
    add_dependencies(protekt_tests protekt-sim)
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_SIM="$<TARGET_FILE:protekt-sim>")

    # The commander measurement: "better than scripted" as a number, reproducible by anyone, with a
    # placebo arm, because the obvious metric (units lost) is won by a commander that does nothing.
    add_executable(protekt-measure tools/measure_commanders.cpp)
    target_link_libraries(protekt-measure PRIVATE protekt_core)
    protekt_warnings(protekt-measure)
    add_dependencies(protekt_tests protekt-measure)
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_MEASURE="$<TARGET_FILE:protekt-measure>")

    # The radar terrain wireframe's frame cost (RADAR3D-2): the mesh alone at both grid steps, and
    # the whole frame with it on and off. The brief asked for this measurement before choosing the
    # step, so the probe stays in the repo with the number it produced.
    add_executable(protekt-meshcost tools/meshcost.cpp)
    target_link_libraries(protekt-meshcost PRIVATE protekt_game protekt_core)
    protekt_warnings(protekt-meshcost)
    add_dependencies(protekt_tests protekt-meshcost)
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_MESHCOST="$<TARGET_FILE:protekt-meshcost>")

    # N6: where the frame's time goes, by phase, in real milliseconds, with the build type printed.
    # Links protekt_app so the renderer is there when the build has one (PROTEKT_RENDER).
    add_executable(protekt-framecost tools/framecost.cpp)
    target_link_libraries(protekt-framecost PRIVATE protekt_app)
    protekt_warnings(protekt-framecost)
    add_dependencies(protekt_tests protekt-framecost)
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_FRAMECOST="$<TARGET_FILE:protekt-framecost>")
    string(TOUPPER "${CMAKE_BUILD_TYPE}" PROTEKT_BT_UPPER)
    target_compile_definitions(protekt-framecost PRIVATE
        PROTEKT_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
        PROTEKT_BUILD_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${PROTEKT_BT_UPPER}}")
    if(PROTEKT_RENDER)
        target_compile_definitions(protekt-framecost PRIVATE PROTEKT_HAVE_VULKAN=1)
        add_dependencies(protekt-framecost protekt_shaders)
    endif()

    # Writes assets/atlas.png from the in-memory atlas builder (the single source of the tiles).
    add_executable(protekt-atlas-gen tools/atlas_gen.cpp)
    target_link_libraries(protekt-atlas-gen PRIVATE protekt_app)
    protekt_warnings(protekt-atlas-gen)
    add_dependencies(protekt_tests protekt-atlas-gen)
    target_compile_definitions(protekt_tests
        PRIVATE PROTEKT_ATLAS_GEN="$<TARGET_FILE:protekt-atlas-gen>")

    # The game itself: a window if SDL3 is there, an offscreen buffer if not.
    add_executable(protekt-game src/app/game_cli.cpp)
    target_link_libraries(protekt-game PRIVATE protekt_app)
    protekt_warnings(protekt-game)
    add_dependencies(protekt_tests protekt-game)
    target_compile_definitions(protekt_tests PRIVATE PROTEKT_GAME="$<TARGET_FILE:protekt-game>")
    if(PROTEKT_RENDER)
        add_dependencies(protekt-game protekt_shaders)
    endif()

    # G191: the launcher's text half, run as a person at a shell runs it.
    if(TARGET protekt-launcher)
        target_sources(protekt_tests PRIVATE tests/test_launcher.cpp)
        add_dependencies(protekt_tests protekt-launcher)
        target_compile_definitions(protekt_tests
            PRIVATE PROTEKT_LAUNCHER="$<TARGET_FILE:protekt-launcher>")
        # G194: preloaded into the built launcher, it types keys and reads the screen back. No
        # sanitizer in it: it is loaded into programs that have none (`env`, `sh`). The path is this
        # one file's definition, so that it rebuilds one test and not all of them.
        add_library(protekt_launcher_shim MODULE tests/launcher_shim.cpp)
        if(SDL3_FOUND)
            target_link_libraries(protekt_launcher_shim PRIVATE SDL3::Headers)
        else()
            target_include_directories(protekt_launcher_shim PRIVATE ${SDL3_INCLUDE_DIRS})
        endif()
        target_link_libraries(protekt_launcher_shim PRIVATE ${CMAKE_DL_LIBS})
        target_compile_options(protekt_launcher_shim PRIVATE -fno-sanitize=all)
        target_link_options(protekt_launcher_shim PRIVATE -fno-sanitize=all)
        protekt_warnings(protekt_launcher_shim)
        add_dependencies(protekt_tests protekt_launcher_shim)
        set_property(SOURCE tests/test_launcher.cpp APPEND PROPERTY COMPILE_DEFINITIONS
            PROTEKT_LAUNCHER_SHIM="$<TARGET_FILE:protekt_launcher_shim>")
    endif()

    # Renders one frame to a PPM: the headless half of the game's eyes.
    if(PROTEKT_RENDER)
        add_executable(protekt-render src/app/render_cli.cpp)
        target_link_libraries(protekt-render PRIVATE protekt_app)
        protekt_warnings(protekt-render)
        add_dependencies(protekt_tests protekt-render)
        target_compile_definitions(protekt_tests
            PRIVATE PROTEKT_RENDER_BIN="$<TARGET_FILE:protekt-render>")
    endif()

    # libFuzzer on the replay parser. The suite already feeds the SAME entry point the corpus and
    # generated inputs on every gate run, so this target is for depth, not for coverage.
    option(PROTEKT_BUILD_FUZZING "Build the libFuzzer targets" OFF)
    if(PROTEKT_BUILD_FUZZING)
        if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            message(FATAL_ERROR "PROTEKT_BUILD_FUZZING requires clang")
        endif()
        add_executable(fuzz_replay fuzz/replay_entry.cpp)
        target_link_libraries(fuzz_replay PRIVATE protekt_core)
        protekt_warnings(fuzz_replay)
        target_compile_options(fuzz_replay PRIVATE -fsanitize=fuzzer,address,undefined
                                                    -fno-omit-frame-pointer)
        target_link_options(fuzz_replay PRIVATE -fsanitize=fuzzer,address,undefined)
        # The dump reader (G23): the same entry the suite feeds, with libFuzzer's main around it.
        add_executable(fuzz_dump fuzz/dump_entry.cpp)
        target_link_libraries(fuzz_dump PRIVATE protekt_app)
        target_compile_definitions(fuzz_dump PRIVATE PROTEKT_FUZZ_DUMP_MAIN=1)
        protekt_warnings(fuzz_dump)
        target_compile_options(fuzz_dump PRIVATE -fsanitize=fuzzer,address,undefined
                                                 -fno-omit-frame-pointer)
        target_link_options(fuzz_dump PRIVATE -fsanitize=fuzzer,address,undefined)
    endif()
endif()