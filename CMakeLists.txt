cmake_minimum_required(VERSION 3.20)
file(STRINGS VERSION SM_VERSION LIMIT_COUNT 1)
project(SuperMetroidSNESRecomp VERSION ${SM_VERSION} LANGUAGES C CXX)

# The shared engine entry owns the build; this project supplies SM hook bodies.

set(CMAKE_C_STANDARD 11)
option(SM_VIEW_ACTIVITY "Process enemies throughout the visible wider view" ON)
add_compile_definitions(SM_VIEW_ACTIVITY=$<BOOL:${SM_VIEW_ACTIVITY}>)
option(SM_RASTER_FULL_COPY "Use full-copy VRAM raster storage as the reference" OFF)
# Use the host-native desktop profile on every supported build target.
if(SNESRECOMP_ENGINE_PATH STREQUAL "lle")
    set(SM_RASTER_IMPL LLE)
else()
    set(SM_RASTER_IMPL NATIVE)
endif()
option(SM_NATIVE_ROW_PLAN "Plan full-view native Mode-1 composition per row" OFF)
option(SM_NATIVE_CENTER_REUSE "Reuse qualified native-center pixels for discrete presentations" OFF)
if(SM_NATIVE_CENTER_REUSE AND (NOT SM_NATIVE_ROW_PLAN OR NOT SM_RASTER_IMPL STREQUAL "NATIVE"))
    message(FATAL_ERROR "SM_NATIVE_CENTER_REUSE requires NATIVE raster and SM_NATIVE_ROW_PLAN")
endif()
set_property(SOURCE src/sm_renderer_native.c src/main.c APPEND PROPERTY COMPILE_DEFINITIONS
    SM_NATIVE_ROW_PLAN=$<BOOL:${SM_NATIVE_ROW_PLAN}>
    SM_NATIVE_CENTER_REUSE=$<BOOL:${SM_NATIVE_CENTER_REUSE}>)
option(SM_RASTER_TRACK_WRITES "Track VRAM writes for title-owned capture intervals" ON)
add_compile_definitions(SM_RASTER_TRACK_WRITES=$<BOOL:${SM_RASTER_TRACK_WRITES}>)
set_property(SOURCE src/sm_renderer.c APPEND PROPERTY COMPILE_DEFINITIONS
    SM_RASTER_FULL_COPY=$<BOOL:${SM_RASTER_FULL_COPY}>)

# CACHE PATH, so -DSNESRECOMP_ROOT=<engine checkout> works -- the framework
# README documents that flag as the way to build a game against an engine
# worktree. A plain set() here created a normal variable that SHADOWED the
# cache entry, so the override was accepted and then silently ignored: the
# build linked this repo's pinned snesrecomp against C emitted by a DIFFERENT
# engine, which surfaces as undefined runner symbols at link time rather than
# as a clear "wrong engine" error. SMW and MMX already use this form.
set(SNESRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/snesrecomp" CACHE PATH
    "Path to the snesrecomp checkout used by this game")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(NOT ANDROID)
    include(CTest)
endif()
# Android uses the SDL2 source tree fetched by android/fetch_sdl.sh. Desktop
# keeps the framework default (currently SDL3).
if(ANDROID)
    set(SNESRECOMP_SDL_BACKEND "SDL2" CACHE STRING
        "SDL backend (SDL3 or SDL2)" FORCE)
endif()

# Gameplay and QoL features ship as packages for the engine's mod runtime
# (snesrecomp docs/MOD_PACKAGES.md); widescreen and presentation FPS stay
# built-in features (src/presentation_settings.c) on the same Mods page.
include(${SNESRECOMP_ROOT}/cmake/SnesGame.cmake)

# Releases contain the complete native program. Missing generated code must
# never silently substitute a first-run compiler wizard for a playable game.
if(SNESRECOMP_SETUP_HOST)
    message(FATAL_ERROR "Super Metroid requires compiled game code. Use snesrecomp/tools/build_game.py with your original ROM.")
endif()

# The desktop host's headers (host_clock.h, ...) moved out of the runner's
# default include set; every target here that uses them needs the directory.
list(APPEND SNESRECOMP_RUNNER_INCLUDE_DIRS ${SNESRECOMP_ROOT}/runner/src/desktop)
# After runner.cmake, so these targets can use ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
# rather than naming runner/src subdirectories themselves -- the runner's
# sources live in layer folders (cpu/, debug/, desktop/, ...) and that
# variable is the framework's contract for finding their headers.
# for the base runner and SNES headers. Optional layers add their own include
# roots through the owning helper, or directly for focused tests/tools that
# compile only that layer.
if(BUILD_TESTING AND NOT ANDROID)
    add_executable(sm_global_controls_test tests/sm_global_controls_test.c)
    target_include_directories(sm_global_controls_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_global_controls COMMAND sm_global_controls_test)
    add_executable(sm_spin_animation_test tests/sm_spin_animation_test.c)
    target_include_directories(sm_spin_animation_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_spin_animation COMMAND sm_spin_animation_test)
    add_executable(sm_difficulty_test tests/sm_difficulty_test.c)
    target_include_directories(sm_difficulty_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_difficulty COMMAND sm_difficulty_test)
    add_executable(sm_activity_test tests/sm_activity_test.c src/sm_activity.c tests/sm_host_units_live.c)
    target_include_directories(sm_activity_test PRIVATE src)
    add_test(NAME sm_visible_enemy_activity COMMAND sm_activity_test)
    add_subdirectory(${SNESRECOMP_ROOT}/runner/tests/raster_snapshot raster-snapshot-tests)
    add_executable(sm_display_test tests/sm_display_test.c src/sm_display.c)
    target_include_directories(sm_display_test PRIVATE
        src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_display_geometry COMMAND sm_display_test)

    # The overlay compositing step (framework helper, this port's only
    # consumer of it so far). See the test's header for why it is worth one.
    add_executable(sm_overlay_blit_test
        tests/sm_overlay_blit_test.c
        ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c)
    target_include_directories(sm_overlay_blit_test PRIVATE
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_overlay_blit COMMAND sm_overlay_blit_test)

    # The open-gesture guard. A host that skips it gets a browser that
    # reopens the frame after it closes, forever -- a frozen game.
    add_executable(sm_savestate_gesture_test
        tests/sm_savestate_gesture_test.c
        ${SNESRECOMP_ROOT}/runner/src/snes_savestate_menu.c
        ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c)
    target_include_directories(sm_savestate_gesture_test PRIVATE
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    # Use the selected desktop backend on every release runner. Looking for
    # SDL2 headers breaks a toolchain which only supplies the default SDL3.
    snesrecomp_target_sdl(sm_savestate_gesture_test)
    add_test(NAME sm_savestate_gesture COMMAND sm_savestate_gesture_test)

    add_executable(ppu_window_test tests/ppu_window_test.c)
    target_include_directories(ppu_window_test PRIVATE
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME ppu_widescreen_windows COMMAND ppu_window_test)
    add_test(NAME sm_rom_identity
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/rom_identity_test.py ${SNESRECOMP_ROOT})
    add_test(NAME sm_door_audio_trace
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/door_audio_trace_test.py)
    add_test(NAME sm_coverage_campaign
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/coverage_campaign_test.py)
    set_tests_properties(sm_coverage_campaign PROPERTIES
        ENVIRONMENT "PYTHONPATH=${SNESRECOMP_ROOT}/recompiler")
    add_subdirectory(${SNESRECOMP_ROOT}/runner/tests/diagnostics diagnostic-writer-tests)

endif()


# Launcher UI backend: the SHARED recomp-ui launcher (F:\Projects\recomp-ui,
# consumed as the ./recomp-ui junction/submodule) so every recomp game drives
# ONE launcher repo. The former in-tree launcher_ng has been retired from the
# engine in favour of this shared, console-agnostic launcher.
# CACHE PATH for the same reason as SNESRECOMP_ROOT: a debug worktree, or a
# build pinned against a specific launcher revision, needs to point this
# somewhere other than the in-tree submodule.
set(RECOMP_UI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/recomp-ui" CACHE PATH
    "Path to the shared recomp-ui checkout used by this game")
include(${RECOMP_UI_ROOT}/recomp_ui.cmake)

if(BUILD_TESTING AND NOT ANDROID)
    add_executable(sm_video_test
        tests/sm_video_test.c src/sm_video.c src/presentation_settings.c tests/sm_host_units_live.c
        src/sm_content_original.c
        ${SNESRECOMP_ROOT}/runner/src/mod_provider_compose.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c)
    target_compile_definitions(sm_video_test PRIVATE RECOMP_LAUNCHER=1 SM_HOST_UNITS_LIVE_VIDEO=1)
    target_include_directories(sm_video_test PRIVATE src ${RECOMP_UI_ROOT}/src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
        ${SNESRECOMP_ROOT}/runner/src/desktop)
    add_test(NAME sm_custom_video
        COMMAND sm_video_test ${CMAKE_CURRENT_BINARY_DIR}/sm-video-test.ini)
    # The same settings as a title that offers only some of the features.
    add_executable(sm_video_offers_test
        tests/sm_video_test.c src/sm_video.c src/presentation_settings.c tests/sm_host_units_live.c
        ${SNESRECOMP_ROOT}/runner/src/mod_provider_compose.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c)
    target_compile_definitions(sm_video_offers_test PRIVATE RECOMP_LAUNCHER=1
        SM_HOST_UNITS_LIVE_VIDEO=1 SM_TEST_WIDESCREEN_ONLY=1)
    target_include_directories(sm_video_offers_test PRIVATE src ${RECOMP_UI_ROOT}/src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS} ${SNESRECOMP_ROOT}/runner/src/desktop)
    add_test(NAME sm_video_offers
        COMMAND sm_video_offers_test ${CMAKE_CURRENT_BINARY_DIR}/sm-video-offers-test.ini)

    # The pause menu's Options tab: guest pause-state effects and pixels. It
    # saves sm-video.ini, so it runs in its own directory, never beside the
    # game executable.
    add_executable(sm_pause_options_test
        tests/sm_pause_options_test.c src/sm_pause_options.c src/sm_video.c src/sm_rom_glyphs.c tests/sm_host_units_live.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c
        ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c
        ${RECOMP_UI_ROOT}/src/common/recomp_runtime_ui.c)
    if(EXISTS "${RECOMP_UI_ROOT}/src/common/launcher_theme_overrides.c")
        target_sources(sm_pause_options_test PRIVATE
            ${RECOMP_UI_ROOT}/src/common/launcher_theme_overrides.c)
    endif()
    target_include_directories(sm_pause_options_test PRIVATE src ${RECOMP_UI_ROOT}/src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
        ${SNESRECOMP_ROOT}/runner/src/desktop)
    # Calibration mode prints the actual golden hashes instead of asserting,
    # so the constants in the test can be regenerated after a layout change.
    if (PAUSE_OPTIONS_TEST_CALIBRATE)
        target_compile_definitions(sm_pause_options_test PRIVATE
            PAUSE_OPTIONS_TEST_CALIBRATE=1)
    endif()
    # sm_pause_options.c includes host_api.h, which includes the SDL boundary
    # header; the test fakes the API so no SDL runs, but the includes and
    # compile definitions still need the selected backend.
    snesrecomp_target_sdl(sm_pause_options_test)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/sm_pause_options_test.d)
    add_test(NAME sm_pause_options COMMAND sm_pause_options_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/sm_pause_options_test.d)

    # The same panel with host feature units off: N/A rows, reasons, and the
    # tab closing when its own unit goes off (the panel's source is compiled
    # into the test so its drawn text can be read back).
    add_executable(sm_pause_units_off_test tests/sm_pause_units_off_test.c src/sm_video.c
        src/sm_rom_glyphs.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c
        ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c
        ${RECOMP_UI_ROOT}/src/common/recomp_runtime_ui.c)
    if(EXISTS "${RECOMP_UI_ROOT}/src/common/launcher_theme_overrides.c")
        target_sources(sm_pause_units_off_test PRIVATE
            ${RECOMP_UI_ROOT}/src/common/launcher_theme_overrides.c)
    endif()
    target_include_directories(sm_pause_units_off_test PRIVATE src tests ${RECOMP_UI_ROOT}/src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
        ${SNESRECOMP_ROOT}/runner/src/desktop)
    if(MSVC)
        target_compile_options(sm_pause_units_off_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(sm_pause_units_off_test PRIVATE -UNDEBUG)
    endif()
    snesrecomp_target_sdl(sm_pause_units_off_test)
    add_test(NAME sm_pause_units_off COMMAND sm_pause_units_off_test)

    add_executable(sm_renderer_test tests/sm_renderer_test.c src/sm_renderer.c src/sm_mode7.c)
    target_include_directories(sm_renderer_test PRIVATE
        src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_custom_renderer
        COMMAND sm_renderer_test ${CMAKE_CURRENT_BINARY_DIR}/sm-renderer-test.capture)
    add_executable(sm_renderer_native_test tests/sm_renderer_test.c
        tests/sm_renderer_native_variant.c src/sm_mode7.c tests/sm_renderer_ppu_stub.c)
    target_include_directories(sm_renderer_native_test PRIVATE
        src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_native_renderer
        COMMAND sm_renderer_native_test ${CMAKE_CURRENT_BINARY_DIR}/sm-renderer-native-test.capture)
    target_compile_definitions(sm_renderer_native_test PRIVATE
        SM_RASTER_FULL_COPY=$<BOOL:${SM_RASTER_FULL_COPY}>
        SM_NATIVE_CENTER_REUSE=1)
    target_compile_definitions(sm_renderer_test PRIVATE
        SM_RASTER_FULL_COPY=$<BOOL:${SM_RASTER_FULL_COPY}>)
    # Compile the new path explicitly, independent of the product default.
    add_executable(sm_row_plan_test tests/sm_row_plan_test.c src/sm_mode7.c tests/sm_renderer_ppu_stub.c)
    target_include_directories(sm_row_plan_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    if(MSVC)
        target_compile_options(sm_row_plan_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(sm_row_plan_test PRIVATE -UNDEBUG)
    endif()
    if(NOT WIN32)
        target_link_libraries(sm_row_plan_test PRIVATE m)
    endif()
    add_test(NAME sm_full_view_row_plan COMMAND sm_row_plan_test)
    add_executable(sm_render_capture_native tools/sm_render_capture.c
        src/sm_renderer_native.c src/sm_video.c src/sm_mode7.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c tests/sm_renderer_ppu_stub.c)
    target_include_directories(sm_render_capture_native PRIVATE src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS} ${SNESRECOMP_ROOT}/runner/src/desktop)
    if(NOT WIN32)
        target_link_libraries(sm_render_capture_native PRIVATE m)
    endif()
    add_executable(sm_renderer_fullcopy_test tests/sm_renderer_test.c
        tests/sm_renderer_variant.c src/sm_mode7.c)
    target_include_directories(sm_renderer_fullcopy_test PRIVATE
        src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    target_compile_definitions(sm_renderer_fullcopy_test PRIVATE SM_RASTER_FULL_COPY=1)
    if(MSVC)
        target_compile_options(sm_renderer_fullcopy_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(sm_renderer_fullcopy_test PRIVATE -UNDEBUG)
    endif()
    if(NOT WIN32)
        target_link_libraries(sm_renderer_fullcopy_test PRIVATE m)
    endif()
    add_test(NAME sm_custom_renderer_fullcopy COMMAND sm_renderer_fullcopy_test
        ${CMAKE_CURRENT_BINARY_DIR}/sm-renderer-fullcopy-test.capture)
    add_executable(sm_mode7_test tests/sm_mode7_test.c src/sm_mode7.c)
    target_include_directories(sm_mode7_test PRIVATE src)
    add_test(NAME sm_custom_mode7 COMMAND sm_mode7_test)
    add_executable(sm_direct_missile_test tests/sm_direct_missile_test.c src/sm_direct_missile.c)
    target_include_directories(sm_direct_missile_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    if(MSVC)
        target_compile_options(sm_direct_missile_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(sm_direct_missile_test PRIVATE -UNDEBUG)
    endif()
    add_test(NAME sm_direct_missile COMMAND sm_direct_missile_test)

    # Feature units against the engine's real feature-group decision, with
    # the real plugins that share a hook, the direct missile and item layout.
    # The second target is the same program as a title whose content has none
    # of the host features (sm_content.h, `offers`).
    set(_sm_units_sources tests/sm_mod_units_test.c src/mods/sm_mod_support.c
        src/mods/sm_site_code.c src/sm_host_units.c src/mods/sm_world.c
        ${SNESRECOMP_ROOT}/runner/src/mod_group.c src/sm_direct_missile.c
        src/mods/sm_movement_plugins.c src/mods/sm_dread_aim.c src/mods/sm_item_layout_plugin.c
        src/mods/sm_controls_plugin.c src/mods/sm_mod_overlay.c src/mods/sm_station_plugins.c
        src/sm_video.c ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/widescreen_mod.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/settings_mod.c
        ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c ${SNESRECOMP_ROOT}/runner/src/sha256.c)
    add_executable(sm_mod_units_test ${_sm_units_sources} src/sm_content_original.c)
    add_executable(sm_plain_content_test ${_sm_units_sources})
    target_compile_definitions(sm_plain_content_test PRIVATE SM_TEST_PLAIN_CONTENT=1)
    foreach(_sm_units_test sm_mod_units_test sm_plain_content_test)
        target_include_directories(${_sm_units_test} PRIVATE src src/mods
            ${SNESRECOMP_RUNNER_INCLUDE_DIRS} ${SNESRECOMP_ROOT}/runner/src/desktop)
        target_link_libraries(${_sm_units_test} PRIVATE recomp-mod-core::core) # sha256.c delegates to it
        if(MSVC)
            target_compile_options(${_sm_units_test} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${_sm_units_test} PRIVATE -UNDEBUG)
        endif()
    endforeach()
    add_test(NAME sm_mod_units COMMAND sm_mod_units_test)
    add_test(NAME sm_plain_content COMMAND sm_plain_content_test)

    # The direct missile bracket through the real load path: the engine's
    # snapshot loader (common_rtl.c whole), this title's state callbacks
    # (sm_rtl.c) and the feature groups as the restore observer. Whole-program
    # LTO drops the loader's entry points the test does not reach, so only the
    # machine below it needs stand-ins; GCC only (the same logic is covered
    # toolchain-independently by snesrecomp tests/v2/test_restore_observer_order.py).
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_executable(sm_state_restore_test tests/sm_state_restore_test.c
            ${SNESRECOMP_ROOT}/runner/src/common_rtl.c ${SNESRECOMP_ROOT}/runner/src/mod_group.c
            ${SNESRECOMP_ROOT}/runner/src/snapshot_guard.c ${SNESRECOMP_ROOT}/runner/src/crc32.c
            ${SNESRECOMP_ROOT}/runner/src/sha256.c
            ${RECOMP_SHARED_CORE_ROOT}/recomp-audio-core/src/recomp_audio.c
            src/sm_rtl.c src/sm_content_original.c src/sm_direct_missile.c src/mods/sm_mod_support.c src/mods/sm_site_code.c)
        target_include_directories(sm_state_restore_test PRIVATE src src/mods
            ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
        target_compile_definitions(sm_state_restore_test PRIVATE
            SNESRECOMP_SETUP_HOST=1 SNESRECOMP_TRACE=0 SDL_MAIN_HANDLED)
        target_compile_options(sm_state_restore_test PRIVATE -UNDEBUG -flto -fwhole-program
            -ffunction-sections -fdata-sections)
        target_link_options(sm_state_restore_test PRIVATE -flto -fwhole-program -Wl,--gc-sections)
        snesrecomp_target_sdl(sm_state_restore_test)
        target_link_libraries(sm_state_restore_test PRIVATE recomp-mod-core::core m)
        add_test(NAME sm_state_restore COMMAND sm_state_restore_test
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    endif()

    # Every mod site against the real source certificate this build generated,
    # through the engine's coverage lookup: covered by a certified routine or
    # declared in src/mods/sm_site_code.c. Needs the generated program.
    if(SNESRECOMP_GENERATED_DIR)
        set(_sm_gen_dir "${SNESRECOMP_GENERATED_DIR}")
    else()
        set(_sm_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    endif()
    if(EXISTS "${_sm_gen_dir}/source_reads_v2.c")
        set(_sm_cover_fixture "${CMAKE_CURRENT_BINARY_DIR}/sm_source_cover_fixture.c")
        add_custom_command(OUTPUT "${_sm_cover_fixture}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/sm_source_cover_fixture.py"
                    "${_sm_gen_dir}" "${_sm_cover_fixture}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/sm_source_cover_fixture.py"
                    "${_sm_gen_dir}/source_reads_v2.c" "${_sm_gen_dir}/mod_hooks_v2.c"
                    "${_sm_gen_dir}/mod_operands_v2.c"
            COMMENT "Super Metroid mod-site coverage fixture" VERBATIM)
        add_executable(sm_source_cover_test tests/sm_source_cover_test.c "${_sm_cover_fixture}"
            src/mods/sm_site_code.c ${SNESRECOMP_ROOT}/runner/src/program_source_cover.c)
        target_include_directories(sm_source_cover_test PRIVATE tests src/mods
            ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
        if(MSVC)
            target_compile_options(sm_source_cover_test PRIVATE /UNDEBUG)
        else()
            target_compile_options(sm_source_cover_test PRIVATE -UNDEBUG)
        endif()
        add_test(NAME sm_source_cover COMMAND sm_source_cover_test)
    else()
        # Said in the test results too, not only here: skipped, not passed.
        message(STATUS "sm_source_cover: no generated program in ${_sm_gen_dir}; the test will be skipped")
        add_test(NAME sm_source_cover COMMAND "${Python3_EXECUTABLE}" -c
            "print('skipped: no generated program (source_reads_v2.c); build the game first'); raise SystemExit(77)")
        set_tests_properties(sm_source_cover PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # super-metroid.controls input transforms against a synthetic WRAM.
    add_executable(sm_controls_test tests/sm_controls_test.c
        ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c)
    target_include_directories(sm_controls_test PRIVATE src/mods
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_controls COMMAND sm_controls_test)

    add_executable(sm_low_health_alarm_test tests/sm_low_health_alarm_test.c)
    target_include_directories(sm_low_health_alarm_test PRIVATE src/mods
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_low_health_alarm COMMAND sm_low_health_alarm_test)

    add_executable(sm_single_missile_doors_test tests/sm_single_missile_doors_test.c)
    target_include_directories(sm_single_missile_doors_test PRIVATE src/mods
        ${SNESRECOMP_ROOT}/runner/src)
    add_test(NAME sm_single_missile_doors COMMAND sm_single_missile_doors_test)
    add_executable(sm_laser_test tests/sm_laser_test.c)
    target_include_directories(sm_laser_test PRIVATE src src/mods
        "${SNESRECOMP_ROOT}/runner/src" "${SNESRECOMP_ROOT}/runner/src/snes")
    add_test(NAME sm_laser_sight COMMAND sm_laser_test)
    add_executable(sm_qol_data_test tests/sm_qol_data_test.c
        src/mods/sm_screen_shake_plugin.c src/mods/sm_station_plugins.c
        src/mods/sm_cinematic_skip_plugin.c)
    target_include_directories(sm_qol_data_test PRIVATE src/mods
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_qol_data_consumers COMMAND sm_qol_data_test)
    add_executable(sm_balance_test tests/sm_balance_test.c src/mods/sm_balance_plugins.c)
    target_include_directories(sm_balance_test PRIVATE src/mods
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_tourian_corpse_palette COMMAND sm_balance_test)
    add_executable(sm_bugfix_test tests/sm_bugfix_test.c src/mods/sm_bugfix_plugins.c)
    target_include_directories(sm_bugfix_test PRIVATE src/mods
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_vanilla_reserve_fixes COMMAND sm_bugfix_test)
    add_executable(sm_world_dump tools/sm_world_dump.c src/mods/sm_world.c)
    target_include_directories(sm_world_dump PRIVATE src/mods)
    add_executable(sm_world_test tests/sm_world_test.c src/mods/sm_world.c)
    # Owned-cartridge probes take explicit ROM/WRAM arguments; they are not
    # synthetic CTest passes or release qualification by themselves.
    add_executable(sm_room_preview_test tests/sm_room_preview_test.c
        src/sm_room_preview.c src/mods/sm_world.c)
    target_include_directories(sm_room_preview_test PRIVATE src)
    add_executable(sm_room_runtime_test tests/sm_room_runtime_test.c
        src/sm_room_runtime.c src/sm_activity.c tests/sm_host_units_live.c src/mods/sm_world.c
        ${SNESRECOMP_ROOT}/runner/src/snes/interp816.c)
    target_include_directories(sm_room_runtime_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_executable(sm_resident_mods_test tests/sm_resident_mods_test.c
        src/mods/sm_difficulty_plugins.c src/sm_room_runtime.c src/sm_activity.c tests/sm_host_units_live.c src/mods/sm_world.c
        ${SNESRECOMP_ROOT}/runner/src/snes/interp816.c)
    target_include_directories(sm_resident_mods_test PRIVATE src src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_executable(sm_room_doors_test tests/sm_room_doors_test.c
        src/sm_room_runtime.c src/sm_activity.c tests/sm_host_units_live.c src/mods/sm_world.c
        ${SNESRECOMP_ROOT}/runner/src/snes/interp816.c)
    target_include_directories(sm_room_doors_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_executable(sm_rooms_test tests/sm_rooms_test.c src/sm_rooms.c src/sm_room_preview.c
        src/sm_room_runtime.c src/sm_room_collision.c src/sm_activity.c tests/sm_host_units_live.c src/mods/sm_world.c
        ${SNESRECOMP_ROOT}/runner/src/snes/interp816.c)
    target_include_directories(sm_rooms_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    # A neighbour that fails never stops the game. Needs SM_TEST_ROM (skipped
    # without it); the ROM is damaged in memory only.
    add_executable(sm_rooms_failure_test tests/sm_rooms_failure_test.c src/sm_rooms.c src/sm_room_preview.c
        src/sm_room_runtime.c src/sm_room_collision.c src/sm_activity.c tests/sm_host_units_live.c src/mods/sm_world.c
        ${SNESRECOMP_ROOT}/runner/src/snes/interp816.c)
    target_include_directories(sm_rooms_failure_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_rooms_failures COMMAND sm_rooms_failure_test)
    set_tests_properties(sm_rooms_failures PROPERTIES SKIP_RETURN_CODE 77)
    foreach(target sm_room_preview_test sm_room_runtime_test sm_room_doors_test sm_rooms_test sm_rooms_failure_test sm_resident_mods_test)
        if(MSVC)
            target_compile_options(${target} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${target} PRIVATE -UNDEBUG -Wall -Wextra)
        endif()
    endforeach()
    target_include_directories(sm_world_test PRIVATE src/mods)
    add_test(NAME sm_world_model COMMAND sm_world_test)
    add_executable(sm_map_test tests/sm_map_test.c src/mods/sm_world.c
        src/mods/sm_map_view.c src/mods/sm_map_art.c
        ${SNESRECOMP_ROOT}/runner/src/sha256.c ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c)
    target_include_directories(sm_map_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    target_link_libraries(sm_map_test PRIVATE recomp-mod-core::core) # sha256.c delegates to it
    add_test(NAME sm_map_views COMMAND sm_map_test)
    add_executable(sm_quit_test tests/sm_quit_test.c src/mods/sm_return_to_title_plugin.c)
    target_include_directories(sm_quit_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_quit_file_select COMMAND sm_quit_test)
    add_executable(sm_movement_test tests/sm_movement_test.c src/mods/sm_movement_plugins.c
        src/mods/sm_controls_plugin.c ${SNESRECOMP_ROOT}/runner/src/snes_overlay_draw.c)
    target_include_directories(sm_movement_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_movement_extras COMMAND sm_movement_test)
    add_executable(sm_item_layout_test tests/sm_item_layout_test.c)
    target_include_directories(sm_item_layout_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_item_layout COMMAND sm_item_layout_test)
    add_executable(sm_dread_aim_test tests/sm_dread_aim_test.c)
    target_include_directories(sm_dread_aim_test PRIVATE src/mods ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_dread_aim COMMAND sm_dread_aim_test)
    add_executable(sm_door_passage_test tests/sm_door_passage_test.c src/sm_room_art.c)
    target_include_directories(sm_door_passage_test PRIVATE src ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
    add_test(NAME sm_door_passage COMMAND sm_door_passage_test)
    add_executable(sm_render_capture tools/sm_render_capture.c src/sm_renderer.c src/sm_video.c src/sm_mode7.c
        ${SNESRECOMP_ROOT}/runner/src/desktop/host_clock.c)
    target_include_directories(sm_render_capture PRIVATE src
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
        ${SNESRECOMP_ROOT}/runner/src/desktop)
    # Assertions are the test oracle, including Release configurations.
    foreach(sm_test sm_video_offers_test sm_display_test sm_overlay_blit_test
            sm_savestate_gesture_test ppu_window_test sm_video_test
            sm_pause_options_test sm_renderer_test sm_renderer_native_test sm_mode7_test
              sm_controls_test sm_global_controls_test sm_spin_animation_test sm_difficulty_test sm_low_health_alarm_test sm_single_missile_doors_test sm_laser_test sm_balance_test sm_qol_data_test sm_bugfix_test sm_world_test sm_map_test sm_quit_test sm_movement_test sm_item_layout_test sm_dread_aim_test sm_door_passage_test)
        if(MSVC)
            target_compile_options(${sm_test} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${sm_test} PRIVATE -UNDEBUG)
        endif()
    endforeach()
    foreach(sm_hd sm_renderer_test sm_renderer_native_test sm_row_plan_test
            sm_renderer_fullcopy_test sm_render_capture sm_render_capture_native)
        target_sources(${sm_hd} PRIVATE ${SNESRECOMP_ROOT}/runner/src/snes/hd_jobs.c
            tests/sm_hd_jobs_ppu_stub.c)
    endforeach()
    foreach(sm_video_target sm_video_test sm_video_offers_test sm_pause_options_test sm_pause_units_off_test
            sm_render_capture sm_render_capture_native)
        target_sources(${sm_video_target} PRIVATE
            ${SNESRECOMP_ROOT}/runner/src/desktop/widescreen_mod.c
            ${SNESRECOMP_ROOT}/runner/src/desktop/settings_mod.c)
    endforeach()
    if(NOT WIN32)
        target_link_libraries(sm_video_test PRIVATE m)
        target_link_libraries(sm_video_offers_test PRIVATE m)
        target_link_libraries(sm_pause_options_test PRIVATE m)
        target_link_libraries(sm_pause_units_off_test PRIVATE m)
        target_link_libraries(sm_renderer_test PRIVATE m)
        target_link_libraries(sm_renderer_native_test PRIVATE m)
        target_link_libraries(sm_render_capture PRIVATE m)
        target_link_libraries(sm_mode7_test PRIVATE m)
    endif()
endif()

# Generated recompiler output lives in the shared build tree, outside Git.
#
if(BUILD_TESTING AND NOT ANDROID)
    foreach(target sm_renderer_test sm_renderer_native_test sm_row_plan_test
                   sm_render_capture_native sm_renderer_fullcopy_test sm_render_capture)
        target_sources(${target} PRIVATE src/sm_room_preview.c src/mods/sm_world.c)
    endforeach()
    # Everything that asks what a room is (sm_room_art.h).
    foreach(target sm_renderer_test sm_renderer_native_test sm_row_plan_test
                   sm_render_capture_native sm_renderer_fullcopy_test sm_render_capture
                   sm_activity_test sm_room_preview_test sm_room_runtime_test
                   sm_resident_mods_test sm_room_doors_test sm_rooms_test sm_rooms_failure_test)
        target_sources(${target} PRIVATE src/sm_room_art.c)
    endforeach()
endif()

# What this port actually owns.
#
# Everything that is not Super Metroid now comes from the framework through
# the snesrecomp_target_* helpers below. This list used to also carry private
# forks of config.c, post_mortem.c, glsl_shader.c, opengl.c and
# fiber_compat.c — roughly 2,400 lines of host code that was either identical
# to the framework's or ahead of it, and which therefore stopped inheriting
# fixes in both directions. The parts this port was ahead on (the Android
# fiber backend, the post-mortem's DB-tripwire and stack/dispatch dumps, the
# GL presenter itself) were moved UP into snesrecomp rather than deleted.
set(SM_HOST_SOURCES
    # game-specific runtime
    src/gen_stubs.c
    src/main.c            # host shim: identity + this title's hooks
    src/sm_host_units.c   # host features as feature units (renderer, rooms, tab)
         # session log, including launcher and early failures
    src/sm_replay.c       # default bounded automatic diagnostic replay
    src/sm_rtl.c          # THE PORT: single-fiber frame model, NMI/IRQ, HDMA
    src/sm_cpu_infra.c    # RtlGameInfo registration
    src/sm_post_mortem.c  # the "sm" crash-report section (framework hook)
    src/sm_spc_player.c   # SPC upload interception
    src/sm_room_art.c     # room recipes a title may replace
    src/sm_room_preview.c # independent connected-room scenery
    src/sm_room_runtime.c src/sm_rooms.c src/sm_seamless.c
    src/sm_room_collision.c src/sm_room_collision_host.c
    src/sm_mode7.c        # SM's mode-7 object projection
    src/sm_display.c      # SM presentation geometry
    src/sm_video.c        # SM aspect/HUD policy + presentation clock
    src/sm_activity.c src/sm_activity_host.c
    src/sm_pause_options.c # 3rd pause tab: the Game Options overlay
    src/sm_rom_glyphs.c    # M2 ROM glyph rasterizer (no asset extraction)
    src/presentation_settings.c         # built-in presentation mod provider
    # Gameplay/QoL mod plugins, selected by mods/preloaded packages
    src/mods/sm_mod_support.c
    src/mods/sm_site_code.c
    src/mods/sm_mod_overlay.c
    src/mods/sm_elevator_plugin.c
    src/mods/sm_shinespark_drain_plugin.c
    src/mods/sm_xray_plugin.c
    src/mods/sm_station_plugins.c
    src/mods/sm_controls_plugin.c
    src/mods/sm_dread_aim.c
    src/mods/sm_item_layout_plugin.c
    src/mods/sm_resident_mods.c
    src/mods/sm_global_controls_plugin.c
    src/mods/sm_spin_animation_plugin.c
    src/mods/sm_difficulty_plugins.c
    src/mods/sm_hud_plugins.c
    src/mods/sm_low_health_alarm_plugin.c
    src/mods/sm_laser_sight_plugin.c
    src/mods/sm_reveal_map_plugin.c
    src/mods/sm_cinematic_skip_plugin.c
    src/mods/sm_door_plugin.c
    src/mods/sm_single_missile_doors_plugin.c
    src/mods/sm_item_pickup_plugin.c
    src/mods/sm_screen_shake_plugin.c
    src/mods/sm_return_to_title_plugin.c
    src/mods/sm_movement_plugins.c
    src/mods/sm_heavy_physics_plugin.c
    src/mods/sm_combat_plugins.c
    src/sm_direct_missile.c
    src/mods/sm_balance_plugins.c
    src/mods/sm_bugfix_plugins.c
    src/mods/sm_world.c
    src/mods/sm_map_view.c
    src/mods/sm_map_art.c
    src/mods/sm_map_plugin.c
)

# A title built from this program (src/sm_content.h): the original here, or a
# derived title in a repository that includes this one with add_subdirectory
# and supplies its own metadata and SmContent definition:
#
#   sm_add_title(<target> [METADATA <title.json>] CONTENT_SOURCES <sources>)
#
# Host sources are kept absolute for that caller. Settings of this directory
# (compile definitions, include folders) do not reach another directory's
# targets, so a caller elsewhere gets them on its target.
list(TRANSFORM SM_HOST_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/"
    OUTPUT_VARIABLE _sm_host_sources)
set_property(GLOBAL PROPERTY SM_HOST_SOURCES "${_sm_host_sources}")
function(sm_add_title target)
    cmake_parse_arguments(TITLE "" "METADATA" "CONTENT_SOURCES" ${ARGN})
    if(TITLE_UNPARSED_ARGUMENTS OR NOT TITLE_CONTENT_SOURCES)
        message(FATAL_ERROR "sm_add_title(${target}): METADATA <file> CONTENT_SOURCES <sources>")
    endif()
    set(_sm "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    get_property(_host GLOBAL PROPERTY SM_HOST_SOURCES)
    set(_metadata)
    if(TITLE_METADATA)
        set(_metadata METADATA "${TITLE_METADATA}")
    endif()
    set(_elsewhere)
    if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL _sm)
        set(_elsewhere
            INCLUDE_DIRECTORIES "${_sm}/src" "${SNESRECOMP_ROOT}/runner/src/desktop"
            DEFINITIONS SM_VIEW_ACTIVITY=$<BOOL:${SM_VIEW_ACTIVITY}>
                        SM_RASTER_TRACK_WRITES=$<BOOL:${SM_RASTER_TRACK_WRITES}>)
        set_property(SOURCE "${_sm}/src/sm_renderer_native.c" "${_sm}/src/main.c"
            APPEND PROPERTY COMPILE_DEFINITIONS
            SM_NATIVE_ROW_PLAN=$<BOOL:${SM_NATIVE_ROW_PLAN}>
            SM_NATIVE_CENTER_REUSE=$<BOOL:${SM_NATIVE_CENTER_REUSE}>)
        set_property(SOURCE "${_sm}/src/sm_renderer.c" APPEND PROPERTY COMPILE_DEFINITIONS
            SM_RASTER_FULL_COPY=$<BOOL:${SM_RASTER_FULL_COPY}>)
    endif()
    snesrecomp_add_game(${target} TIER2 ${_metadata}
        SOURCES ${_host} ${TITLE_CONTENT_SOURCES}
        ${_elsewhere}
        IDENTITY_SOURCES "${_sm}/src/sm_replay.c" "${_sm}/src/sm_rtl.c" ${TITLE_CONTENT_SOURCES}
        NATIVE_RENDERER "${_sm}/src/sm_renderer_native.c"
        REFERENCE_RENDERER "${_sm}/src/sm_renderer.c"
        RENDERER_DEFINE SM_NATIVE_RASTER
        RENDERER_DEFINITION_SOURCES "${_sm}/src/main.c")
endfunction()

sm_add_title(SuperMetroidSNESRecomp CONTENT_SOURCES src/sm_content_original.c)
