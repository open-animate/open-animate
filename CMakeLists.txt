cmake_minimum_required(VERSION 3.28)

# The oldest macOS a Mac's build runs on (before the project line, which sets up the compiler): Homebrew's libraries run
# on the macOS they were made for or newer.
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Oldest macOS the app runs on")

project(OpenAnimate VERSION 0.2.0 LANGUAGES C CXX)
# What a test build is of its version: "Alpha 1", "Beta 1" or "Release Candidate 1", and so on. Empty for the release.
set(OANIM_VERSION_LABEL "")
if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 20)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Put every executable and DLL (ours, SDL3, Python) in one folder so the app runs in place.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

include(cmake/Dependencies.cmake)

set(OANIM_SOURCES
  src/main.cc
  src/anim/animation.cc
  src/anim/bone_curve.cc
  src/anim/controller.cc
  src/anim/controller_preview.cc
  src/anim/drivers.cc
  src/anim/edit_pose.cc
  src/anim/frame_by_frame.cc
  src/anim/frame_convert.cc
  src/anim/expression.cc
  src/anim/channel.cc
  src/anim/deform.cc
  src/anim/bevel.cc
  src/anim/line_align.cc
  src/anim/subdivide.cc
  src/anim/vector_deform.cc
  src/anim/shape_limit.cc
  src/anim/follow_point.cc
  src/anim/keep_poses.cc
  src/anim/merge.cc
  src/anim/shape_tree.cc
  src/anim/draw_order.cc
  src/anim/switch.cc
  src/anim/bone_family.cc
  src/anim/layer_pick.cc
  src/anim/joint_patch.cc
  src/anim/dynamics.cc
  src/anim/sculpt.cc
  src/anim/timing_curve.cc
  src/anim/onion.cc
  src/anim/motion_path.cc
  src/anim/reference.cc
  src/assets/asset_library.cc
  src/assets/brushes.cc
  src/assets/theme_import.cc
  src/assets/brush_carry.cc
  src/assets/brush_import.cc
  src/assets/brush_pack.cc
  src/assets/brush_presets.cc
  src/assets/draw_presets.cc
  src/assets/sculpt_presets.cc
  src/core/app_files.cc
  src/core/log.cc
  src/core/parallel.cc
  src/core/profile.cc
  src/data/bones.cc
  src/data/camera.cc
  src/data/color_pick.cc
  src/data/camera_canvas.cc
  src/data/document.cc
  src/data/document_layers.cc
  src/data/layer.cc
  src/data/line_connect.cc
  src/data/line_cut.cc
  src/data/stroke_cut.cc
  src/data/material.cc
  src/data/annotations.cc
  src/data/guide_follow.cc
  src/data/layer_mirror.cc
  src/anim/action_mirror.cc
  src/anim/symmetrize_keys.cc
  src/data/media_layer.cc
  src/data/raster.cc
  src/data/raster_mask.cc
  src/data/pixel_transform.cc
  src/data/raster_trace.cc
  src/data/fill_area.cc
  src/data/fill_paint.cc
  src/data/text.cc
  src/ops/text_ops.cc
  src/editors/text_panel.cc
  src/editors/text_tool.cc
  src/text/text_layer.cc
  src/data/vector.cc
  src/data/grid.cc
  src/data/gradient.cc
  src/anim/gradient_shown.cc
  src/ops/gradient_ops.cc
  src/ops/shape_tree_ops.cc
  src/editors/gradient_panel.cc
  src/editors/panel_defaults.cc
  src/data/ink_stroke.cc
  src/data/traced_stabilizer.cc
  src/data/wobble_filter.cc
  src/data/quick_shape.cc
  src/editors/brush_editor.cc
  src/editors/brush_pack_window.cc
  src/editors/brush_outline.cc
  src/editors/brush_pad.cc
  src/editors/console.cc
  src/editors/driver_ui.cc
  src/editors/editors.cc
  src/editors/ui_reorder.cc
  src/editors/color_picker.cc
  src/editors/number_field.cc
  src/editors/draw_shelf.cc
  src/editors/draw_header_items.cc
  src/editors/motion_path_shelf.cc
  src/editors/sculpt_shelf.cc
  src/editors/tool_shelf.cc
  src/editors/layers_editor.cc
  src/editors/asset_shelf.cc
  src/editors/switch_thumbnails.cc
  src/editors/controller_thumbnails.cc
  src/editors/pose_thumbnails.cc
  src/editors/preferences_window.cc
  src/editors/header_row.cc
  src/editors/properties.cc
  src/editors/text_editor.cc
  src/editors/operator_search.cc
  src/editors/timeline.cc
  src/editors/statistics.cc
  src/editors/frame_shelf.cc
  src/editors/timeline_frames.cc
  src/editors/timeline_media.cc
  src/editors/timeline_path.cc
  src/editors/overlay_contrast.cc
  src/editors/select_box.cc
  src/editors/box_fit.cc
  src/editors/camera_view.cc
  src/editors/viewport.cc
  src/gpu/brush_dabs.cc
  src/gpu/raster_paint.cc
  src/gpu/raster_wand.cc
  src/data/fill_bucket.cc
  src/data/vector_fill.cc
  src/data/raster_warp.cc
  src/gpu/raster_traced.cc
  src/gpu/traced_stroke.cc
  src/io/stroke_json.cc
  src/web/ipad_live.cc
  src/gpu/line_art.cc
  src/gpu/line_art_trim.cc
  src/gpu/gl.cc
  src/gpu/gpu_device_gl.cc
  src/gpu/overlay_renderer.cc
  src/gpu/camera_image.cc
  src/gpu/onion_pictures.cc
  src/gpu/scene_renderer.cc
  src/gpu/tessellate.cc
  src/io/detail_legacy.cc
  src/io/oanim_file.cc
  src/io/pdf_export.cc
  src/io/svg_export.cc
  src/io/vector_export.cc
  src/media/audio.cc
  src/media/media.cc
  src/ops/anim_ops.cc
  src/ops/motion_path_ops.cc
  src/ops/draw_order_ops.cc
  src/ops/mask_ops.cc
  src/ops/material_ops.cc
  src/ops/annotation_ops.cc
  src/ops/media_ops.cc
  src/ops/asset_ops.cc
  src/ops/brush_pack_ops.cc
  src/ops/driver_ops.cc
  src/ops/builtin_ops.cc
  src/ops/file_ops.cc
  src/ops/user_settings.cc
  src/ops/layer_ops.cc
  src/ops/layer_clipboard.cc
  src/ops/pose_clipboard.cc
  src/ops/pose_library.cc
  src/ops/op_options.cc
  src/ops/op_options.cc
  src/ops/operator.cc
  src/ops/rig_ops.cc
  src/ops/draw_ops.cc
  src/anim/edit_frame_zero.cc
  src/ops/frame_ops.cc
  src/ops/raster_select_ops.cc
  src/ops/raster_transform_ops.cc
  src/ops/raster_warp_ops.cc
  src/ops/layer_convert_ops.cc
  src/ops/layer_transform.cc
  src/editors/raster_select.cc
  src/ops/sculpt_ops.cc
  src/ops/undo.cc
  src/ops/view_state.cc
  src/ops/vector_ops.cc
  src/python/py_runtime.cc
  src/rna/rna.cc
  src/ui/icons.cc
  src/ui/rings.cc
  src/ui/theme.cc
  src/ui/ui_colors.cc
  src/ui/color_rules.cc
  src/ui/colour_sample.cc
  src/wm/app.cc
  src/wm/cursor.cc
  src/wm/event_system.cc
  src/wm/file_dialog.cc
  src/wm/input_log.cc
  src/wm/ipad_link.cc
  src/wm/ipad_server.cc
  ${qrcodegen_SOURCE_DIR}/cpp/qrcodegen.cpp
  src/wm/pen_input.cc
  src/wm/pen_usual.cc
  src/wm/tool_pie.cc
  src/wm/trackpad.cc
  src/wm/pen_wintab.cc
  src/wm/keymap.cc
  src/wm/remote.cc
  src/wm/bug_report.cc
  src/wm/render_animation.cc
  src/wm/splash.cc
)

# What each system does its own way: crash reports, text layout, reading and writing media, the clipboard's pictures,
# files dragged in, the screen's eyedropper.
if(WIN32)
  list(APPEND OANIM_SOURCES
    src/core/crash.cc
    src/editors/screen_eyedropper.cc
    src/media/media_decode_win.cc
    src/media/video_write.cc
    src/text/text_outline.cc
    src/wm/clipboard_image.cc
    src/wm/file_drop.cc
    src/wm/system_contrast.cc
    src/wm/window_order.cc
  )
else()
  # (The Mac's too, with what differs there told apart inside.)
  list(APPEND OANIM_SOURCES
    src/core/crash_linux.cc
    src/editors/screen_eyedropper_linux.cc
    src/media/media_decode_ffmpeg.cc
    src/media/video_write_ffmpeg.cc
    src/text/text_outline_linux.cc
    src/wm/clipboard_image_linux.cc
    src/wm/file_drop_linux.cc
    src/wm/window_linux.cc
  )
endif()

if(APPLE)
  list(APPEND OANIM_SOURCES src/wm/trackpad_mac.mm)
  set_source_files_properties(src/wm/trackpad_mac.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
endif()

add_executable(OpenAnimate ${OANIM_SOURCES})
if(APPLE)
  target_link_libraries(OpenAnimate PRIVATE "-framework Cocoa")
endif()
if(WIN32)
  # The app's icon (data/icon), embedded so Explorer, the shortcuts and the taskbar show it.
  target_sources(OpenAnimate PRIVATE src/app.rc)
endif()
if(MSVC)
  # Clipper2's inline code, optimized in here, has unreachable code of its own (C4702 comes from the
  # optimizer, past any pragma), as has NanoSVG's in the icons.
  set_source_files_properties(src/anim/merge.cc src/anim/shape_tree.cc src/data/fill_area.cc src/ui/icons.cc PROPERTIES COMPILE_OPTIONS "/wd4702")
endif()

target_include_directories(OpenAnimate PRIVATE src)
# Header-only libraries as system headers, so /W4 doesn't report their warnings.
target_include_directories(OpenAnimate SYSTEM PRIVATE ${earcut_SOURCE_DIR}/include ${json_SOURCE_DIR}/single_include
  ${qrcodegen_SOURCE_DIR}/cpp ${nanosvg_SOURCE_DIR}/src)
# The QR code maker is someone else's code: built, not held to /W4.
set_source_files_properties(${qrcodegen_SOURCE_DIR}/cpp/qrcodegen.cpp PROPERTIES COMPILE_OPTIONS $<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>)
target_link_libraries(OpenAnimate PRIVATE oanim_imgui SDL3::SDL3 pybind11::embed miniz Clipper2)
if(WIN32)
  target_link_libraries(OpenAnimate PRIVATE opengl32 ws2_32 bcrypt dbghelp dwrite
    mfplat mfreadwrite mfuuid windowscodecs ole32 propsys shell32)
  target_compile_definitions(OpenAnimate PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
  )
else()
  # FFmpeg reads and writes media; HarfBuzz, FriBidi and Fontconfig lay out text (with FreeType, cmake/Dependencies.cmake).
  target_link_libraries(OpenAnimate PRIVATE OpenGL::GL Threads::Threads ${CMAKE_DL_LIBS}
    PkgConfig::OANIM_FFMPEG PkgConfig::OANIM_TEXT)
endif()
# The version, shown in the app and in the executable's properties.
string(STRIP "${PROJECT_VERSION} ${OANIM_VERSION_LABEL}" OANIM_VERSION_SHOWN)
set_property(SOURCE src/core/app_files.cc APPEND PROPERTY COMPILE_DEFINITIONS "OANIM_VERSION=\"${OANIM_VERSION_SHOWN}\"")
if(WIN32)
  set_property(SOURCE src/app.rc APPEND PROPERTY COMPILE_DEFINITIONS
    OANIM_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} OANIM_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    OANIM_VERSION_PATCH=${PROJECT_VERSION_PATCH})
endif()
# Where a build reads its scripts and Python from (core/app_files.hh), kept out of the executable so that a packaged
# one names no folder of the computer it was built on.
file(GENERATE OUTPUT $<TARGET_FILE_DIR:OpenAnimate>/source_paths.txt
  CONTENT "${CMAKE_SOURCE_DIR}\n${OANIM_PYTHON_ROOT}\n")
# For working on Open Animate itself: ImGui's red notes over the window about mistakes in the interface's code (two
# widgets with one id). Off, as those who only use it can do nothing about them.
option(OANIM_DEV_WARNINGS "Show ImGui's notes about interface mistakes over the window" OFF)
if(OANIM_DEV_WARNINGS)
  set_property(SOURCE src/wm/app.cc APPEND PROPERTY COMPILE_DEFINITIONS OANIM_DEV_WARNINGS)
endif()

if(MSVC)
  target_compile_options(OpenAnimate PRIVATE /W4 /utf-8 /permissive-)
  # The Python module's bindings, the viewport and the channels outgrow an object file's usual count of sections.
  set_source_files_properties(src/python/py_runtime.cc src/editors/viewport.cc src/anim/animation.cc
                              PROPERTIES COMPILE_OPTIONS /bigobj)
else()
  # Products and sums as MSVC makes them, each rounded on its own: a drawing comes out the same on both.
  target_compile_options(OpenAnimate PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)
  # Function names in a crash report's call stack (core/crash_linux.cc), and SDL3 found beside the app wherever it is.
  set_target_properties(OpenAnimate PROPERTIES ENABLE_EXPORTS TRUE BUILD_RPATH_USE_ORIGIN TRUE)
  if(APPLE)
    # Beside the program in a build, in the app's Contents/Frameworks once packaged (tools/package_mac.py).
    set_target_properties(OpenAnimate PROPERTIES BUILD_RPATH "@loader_path;@loader_path/../Frameworks")
  else()
    set_target_properties(OpenAnimate PROPERTIES BUILD_RPATH "$ORIGIN;$ORIGIN/lib")
    # As the older tag, which also finds what the packaged libraries in lib/ load in their turn (tools/package_linux.py).
    target_link_options(OpenAnimate PRIVATE -Wl,--disable-new-dtags)
  endif()
endif()

if(WIN32)
  # A windowed app (no console window when opened from a shortcut) that still uses main().
  # main.cc reattaches to the terminal's console when run from one.
  set_target_properties(OpenAnimate PROPERTIES WIN32_EXECUTABLE TRUE)
  target_link_options(OpenAnimate PRIVATE /ENTRY:mainCRTStartup /PDBALTPATH:%_PDB%)

  # The embedded interpreter loads python3XX.dll at startup; copy it next to the executable.
  add_custom_command(TARGET OpenAnimate POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${OANIM_PYTHON_ROOT}/python${Python_VERSION_MAJOR}${Python_VERSION_MINOR}.dll"
      "${OANIM_PYTHON_ROOT}/python3.dll"
      $<TARGET_FILE_DIR:OpenAnimate>
  )
endif()
add_custom_command(TARGET OpenAnimate POST_BUILD
  # The interface fonts (Inter), so a copy of the build (tools/run_openanimate.ps1) has them.
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/fonts" $<TARGET_FILE_DIR:OpenAnimate>/fonts
  # The brushes that come with the app (assets/asset_library.hh, builtin_shapes_dir).
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/brushes" $<TARGET_FILE_DIR:OpenAnimate>/brushes
  # The splash screen's picture (wm/splash.cc).
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data/splash" $<TARGET_FILE_DIR:OpenAnimate>/splash
)

enable_testing()
add_test(NAME milestone_1_gate
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_milestone_1_gate.py)
add_test(NAME rna_and_undo
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rna_and_undo.py)
add_test(NAME text_and_console
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_and_console.py)
add_test(NAME drawing_and_layers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drawing_and_layers.py)
add_test(NAME add_menu
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_add_menu.py)
add_test(NAME add_menu_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_add_menu_bones.py)
add_test(NAME header_menu_place
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_header_menu_place.py)
add_test(NAME knife_one_go
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_knife_one_go.py)
add_test(NAME modifier_show_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_modifier_show_points.py)
add_test(NAME make_segment
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_make_segment.py)
add_test(NAME merge
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_merge.py)
add_test(NAME save_and_open
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_save_and_open.py)
add_test(NAME shape_tool
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_tool.py)
add_test(NAME frames_and_playback
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frames_and_playback.py)
add_test(NAME user_scripts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_user_scripts.py)
add_test(NAME user_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_user_settings.py)
add_test(NAME store_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_store_settings.py)
add_test(NAME brushes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brushes.py)
add_test(NAME brush_drawing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_drawing.py)
add_test(NAME raster COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster.py)
add_test(NAME raster_layer_fixes COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster_layer_fixes.py)
add_test(NAME stretched_parent_moves COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stretched_parent_moves.py)
add_test(NAME put_keys_hold_poses COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_put_keys_hold_poses.py)
add_test(NAME sculpt_cage_limits COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sculpt_cage_limits.py)
add_test(NAME raster_selection COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster_selection.py)
add_test(NAME fill_bucket COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_bucket.py)
add_test(NAME fill_bucket_vector COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_bucket_vector.py)
add_test(NAME pen_sharp_points COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pen_sharp_points.py)
add_test(NAME line_open_end_handles COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_open_end_handles.py)
add_test(NAME line_sweep_fixes COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_sweep_fixes.py)
add_test(NAME edge_select COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edge_select.py)
add_test(NAME raster_sculpt COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster_sculpt.py)
add_test(NAME save_overwrite COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_save_overwrite.py)
add_test(NAME transform_pixels COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_transform_pixels.py)
add_test(NAME layer_convert COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_convert.py)
add_test(NAME transform_layers COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_transform_layers.py)
add_test(NAME transform_box COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_transform_box.py)
add_test(NAME raster_traced
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster_traced.py)
add_test(NAME anti_alias_px
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_anti_alias_px.py)
add_test(NAME edge_inside
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edge_inside.py)
add_test(NAME solid_live_detail
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_solid_live_detail.py)
add_test(NAME paint_detail
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paint_detail.py)
add_test(NAME stamp_rules
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stamp_rules.py)
add_test(NAME tip_image_order
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_image_order.py)
add_test(NAME tip_image_mode
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_image_mode.py)
add_test(NAME tip_ink_box
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_ink_box.py)
add_test(NAME tip_full_size
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_full_size.py)
add_test(NAME tip_shrink
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_shrink.py)
add_test(NAME ribbon_strip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ribbon_strip.py)
add_test(NAME ribbon_edges
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ribbon_edges.py)
add_test(NAME stretched_tip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stretched_tip.py)
add_test(NAME layer_colors
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_colors.py)
add_test(NAME line_color_changes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_color_changes.py)
add_test(NAME continuous_spray
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_continuous_spray.py)
add_test(NAME select_box_once
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_select_box_once.py)
add_test(NAME stroke_keys_wait
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stroke_keys_wait.py)
add_test(NAME box_select_one_step
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_box_select_one_step.py)
add_test(NAME focus_lost
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_focus_lost.py)
add_test(NAME select_box_cancel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_select_box_cancel.py)
add_test(NAME draw_tool_wires
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_tool_wires.py)
add_test(NAME bone_copies_and_ids
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_copies_and_ids.py)
add_test(NAME brush_advanced
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_advanced.py)
add_test(NAME brush_pictures_at_once
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_pictures_at_once.py)
add_test(NAME zoom_settles_same
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_zoom_settles_same.py)
add_test(NAME layers_selected_rows_lit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layers_selected_rows_lit.py)
add_test(NAME layers_long_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layers_long_names.py)
add_test(NAME layers_columns
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layers_columns.py)
add_test(NAME shape_panel_eyedropper_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_panel_eyedropper_key.py)
add_test(NAME colours_under_pointer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_colours_under_pointer.py)
add_test(NAME rim_own_colour
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rim_own_colour.py)
add_test(NAME brush_edit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_edit.py)
add_test(NAME gizmo_pivot_undo
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gizmo_pivot_undo.py)
add_test(NAME key_button_column
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_key_button_column.py)
add_test(NAME brush_page
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_page.py)
add_test(NAME color_picker
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_color_picker.py)
add_test(NAME trackpad
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_trackpad.py)
add_test(NAME icon_density
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_icon_density.py)
add_test(NAME file_troubles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_file_troubles.py)
add_test(NAME on_path_held_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_on_path_held_keys.py)
add_test(NAME path_key_add_under_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_path_key_add_under_actions.py)
add_test(NAME motion_path_key_in_place
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_key_in_place.py)
add_test(NAME constraints_flipped_parent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_constraints_flipped_parent.py)
add_test(NAME unkeyed_under_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_unkeyed_under_action.py)
add_test(NAME deform_far_small
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_far_small.py)
add_test(NAME media_sound_in_step
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media_sound_in_step.py)
add_test(NAME faded_masked_apart
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_faded_masked_apart.py)
add_test(NAME shape_read_steady
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_read_steady.py)
add_test(NAME fill_cut_follows
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_cut_follows.py)
add_test(NAME cut_offset_turns
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_offset_turns.py)
add_test(NAME paint_edit_frame_zero_curve
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paint_edit_frame_zero_curve.py)
add_test(NAME cut_edit_frame_zero
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_edit_frame_zero.py)
add_test(NAME cut_side_straight
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_side_straight.py)
add_test(NAME cut_corner_knot
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_corner_knot.py)
add_test(NAME cut_two_point_fill
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_two_point_fill.py)
add_test(NAME render_format_from_name
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_render_format_from_name.py)
add_test(NAME moved_keys_mirrored
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_moved_keys_mirrored.py)
add_test(NAME move_to_layer_places
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_move_to_layer_places.py)
add_test(NAME deform_squeezed_reach
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_squeezed_reach.py)
add_test(NAME opened_after_gradient
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_opened_after_gradient.py)
add_test(NAME adjust_keeps_brush
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_adjust_keeps_brush.py)
add_test(NAME boolean_cutter_stays
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_boolean_cutter_stays.py)
add_test(NAME drop_stroke
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drop_stroke.py)
add_test(NAME duplicate_nested_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_duplicate_nested_bones.py)
add_test(NAME end_pulled_out
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_end_pulled_out.py)
add_test(NAME ik_two_hands
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_two_hands.py)
add_test(NAME reference_of_rig
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_of_rig.py)
add_test(NAME text_converted_whole
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_converted_whole.py)
add_test(NAME canvas_flips
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_canvas_flips.py)
add_test(NAME reference_smooth_both
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_smooth_both.py)
add_test(NAME copied_group_own_place
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copied_group_own_place.py)
add_test(NAME copy_in_copied_group
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copy_in_copied_group.py)
add_test(NAME paste_keys_one_number_linked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_keys_one_number_linked.py)
add_test(NAME switch_ungroup_top
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_ungroup_top.py)
add_test(NAME line_widths_between_scales
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_widths_between_scales.py)
add_test(NAME flipped_parent_let_go
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_flipped_parent_let_go.py)
add_test(NAME pose_bends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_bends.py)
add_test(NAME poses_new_rest
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_poses_new_rest.py)
add_test(NAME rest_driven_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rest_driven_bones.py)
add_test(NAME rest_with_first_pose
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rest_with_first_pose.py)
add_test(NAME subdivide_constraints
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_subdivide_constraints.py)
add_test(NAME edit_hung_children_stay
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_hung_children_stay.py)
add_test(NAME independent_angle_stays
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_independent_angle_stays.py)
add_test(NAME ik_keep_angle_body_moved
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_keep_angle_body_moved.py)
add_test(NAME duplicate_connected
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_duplicate_connected.py)
add_test(NAME added_line_stamps_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_added_line_stamps_kept.py)
add_test(NAME cycle_new_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cycle_new_points.py)
add_test(NAME shape_joins_followed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_joins_followed.py)
add_test(NAME edit_picked_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_picked_ends.py)
add_test(NAME pinned_leg_cycle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_leg_cycle.py)
add_test(NAME keep_animation_cycle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_animation_cycle.py)
add_test(NAME locked_artwork
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_locked_artwork.py)
add_test(NAME edit_frame_zero_line_art
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_frame_zero_line_art.py)
add_test(NAME bake_looping_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bake_looping_keys.py)
add_test(NAME snap_two_bone_layers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_snap_two_bone_layers.py)
add_test(NAME copy_of_flat_original
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copy_of_flat_original.py)
add_test(NAME path_key_picks_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_path_key_picks_kept.py)
add_test(NAME pinned_posed_on_0
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_posed_on_0.py)
add_test(NAME insert_key_looping_chain
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_insert_key_looping_chain.py)
add_test(NAME pinned_arm_moved_from_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_arm_moved_from_shown.py)
add_test(NAME new_points_key_nothing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_new_points_key_nothing.py)
add_test(NAME shape_splits_followed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_splits_followed.py)
add_test(NAME link_keys_where_read
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_link_keys_where_read.py)
add_test(NAME insert_key_bone_size
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_insert_key_bone_size.py)
add_test(NAME on_path_inner_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_on_path_inner_bones.py)
add_test(NAME driven_copy_look
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_driven_copy_look.py)
add_test(NAME insert_key_pinned_arm
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_insert_key_pinned_arm.py)
add_test(NAME pinned_arm_hand_hung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_arm_hand_hung.py)
add_test(NAME locked_made_anew
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_locked_made_anew.py)
add_test(NAME live_copy_first_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_copy_first_key.py)
add_test(NAME split_sub_shapes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_split_sub_shapes.py)
add_test(NAME flat_points_stay
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_flat_points_stay.py)
add_test(NAME pinned_leg_all_cycle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_leg_all_cycle.py)
add_test(NAME edits_by_a_hair
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edits_by_a_hair.py)
add_test(NAME mirror_locked_side
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_locked_side.py)
add_test(NAME locked_paths
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_locked_paths.py)
add_test(NAME join_fills_sub_shapes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_join_fills_sub_shapes.py)
add_test(NAME split_hole_moves
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_split_hole_moves.py)
add_test(NAME subdivide_hung_child
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_subdivide_hung_child.py)
add_test(NAME only_bones_hung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_only_bones_hung.py)
add_test(NAME bone_follow_children_stay
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_follow_children_stay.py)
add_test(NAME bone_follow_hung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_follow_hung.py)
add_test(NAME pinned_hand_no_rotation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_hand_no_rotation.py)
add_test(NAME pinned_hand_constrained
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_hand_constrained.py)
add_test(NAME fix_replace_pinned_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fix_replace_pinned_key.py)
add_test(NAME fix_replace_pinned_turn
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fix_replace_pinned_turn.py)
add_test(NAME color_keys_under_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_color_keys_under_action.py)
add_test(NAME color_keys_edit_frame_zero
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_color_keys_edit_frame_zero.py)
add_test(NAME color_keys_mirror_timeline
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_color_keys_mirror_timeline.py)
add_test(NAME copy_recolor_under_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copy_recolor_under_action.py)
add_test(NAME push_recolor_keyed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_push_recolor_keyed.py)
add_test(NAME joint_patch_copies
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_copies.py)
add_test(NAME joint_patch_symmetrize
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_symmetrize.py)
add_test(NAME joint_patch_live_copy
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_live_copy.py)
add_test(NAME joint_patch_shape_bone
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_shape_bone.py)
add_test(NAME action_mirror_joint_patch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_mirror_joint_patch.py)
add_test(NAME joint_patch_sized
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_sized.py)
add_test(NAME pinned_forearm_limit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_forearm_limit.py)
add_test(NAME pinned_forearm_limit_under
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_forearm_limit_under.py)
add_test(NAME symmetrize_two_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_two_fixes.py)
add_test(NAME fix_replace_pinned_sized
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fix_replace_pinned_sized.py)
add_test(NAME fix_replace_path_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fix_replace_path_key.py)
add_test(NAME picker_frame_left
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_picker_frame_left.py)
add_test(NAME number_given_up
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_number_given_up.py)
add_test(NAME joint_patch_drawn
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_drawn.py)
add_test(NAME joint_patch_export
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_export.py)
add_test(NAME joint_patch_line_art
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_line_art.py)
add_test(NAME symmetrize_other_sides
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_other_sides.py)
add_test(NAME mask_rows_picked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_rows_picked.py)
add_test(NAME rest_pose_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rest_pose_ends.py)
add_test(NAME masks_after_changes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_masks_after_changes.py)
add_test(NAME cut_keeps_align
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_keeps_align.py)
add_test(NAME window_knife_bent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_knife_bent.py)
add_test(NAME splits_follow
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_splits_follow.py)
add_test(NAME motion_path_on_path_loop
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_on_path_loop.py)
add_test(NAME ik_key_between
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_key_between.py)
add_test(NAME curve_flip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_curve_flip.py)
add_test(NAME flip_bend_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_flip_bend_flipped.py)
add_test(NAME rotate_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rotate_flipped.py)
add_test(NAME limit_arc_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_limit_arc_flipped.py)
add_test(NAME action_arc_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_arc_flipped.py)
add_test(NAME rotate_flipped_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rotate_flipped_layer.py)
add_test(NAME turn_snap_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_turn_snap_flipped.py)
add_test(NAME alt_grab_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_alt_grab_flipped.py)
add_test(NAME edits_keep_own_flip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edits_keep_own_flip.py)
add_test(NAME no_length_bone_held
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_no_length_bone_held.py)
add_test(NAME look_at_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_look_at_flipped.py)
add_test(NAME pose_paste_ik_chain
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_paste_ik_chain.py)
add_test(NAME posed_flip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_posed_flip.py)
add_test(NAME move_to_layer_holds
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_move_to_layer_holds.py)
add_test(NAME fill_bucket_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_bucket_keys.py)
add_test(NAME line_cut_follows
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_cut_follows.py)
add_test(NAME hole_handles_follow
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_hole_handles_follow.py)
add_test(NAME cut_keeps_handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_keeps_handles.py)
add_test(NAME cut_pieces_follow
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_pieces_follow.py)
add_test(NAME cut_on_every_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_on_every_frame.py)
add_test(NAME path_of_frames
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_path_of_frames.py)
add_test(NAME two_of_a_kind
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_two_of_a_kind.py)
add_test(NAME quit_renderers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_quit_renderers.py)
add_test(NAME idle_memory
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_idle_memory.py)
add_test(NAME use_pressure
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_use_pressure.py)
add_test(NAME brush_preset_update
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_preset_update.py)
add_test(NAME traced_vector
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_vector.py)
add_test(NAME boil_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_boil_shown.py)
add_test(NAME stamp_animation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stamp_animation.py)
add_test(NAME traced_dual
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_dual.py)
add_test(NAME traced_watercolor
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_watercolor.py)
add_test(NAME traced_water_edge
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_water_edge.py)
add_test(NAME traced_vector_watercolor
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_vector_watercolor.py)
add_test(NAME line_art
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_art.py)
add_test(NAME line_blend
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_blend.py)
add_test(NAME line_blend_paths
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_blend_paths.py)
add_test(NAME live_line_blend
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_line_blend.py)
add_test(NAME wet_mix_fit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_wet_mix_fit.py)
add_test(NAME mix_pick
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mix_pick.py)
add_test(NAME mix_remix
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mix_remix.py)
add_test(NAME live_mixing_paint
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_mixing_paint.py)
add_test(NAME mix_rules
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mix_rules.py)
add_test(NAME mix_opacity_dynamics
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mix_opacity_dynamics.py)
add_test(NAME blend_carry
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_blend_carry.py)
add_test(NAME raster_mix_normal
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster_mix_normal.py)
add_test(NAME blend_clear_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_blend_clear_layer.py)
add_test(NAME dual_tip_grain
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_dual_tip_grain.py)
add_test(NAME brush_layers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_layers.py)
add_test(NAME brush_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_sweep_fixes.py)
add_test(NAME taper_starting_ending
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_taper_starting_ending.py)
add_test(NAME raster_mix_pressure
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_raster_mix_pressure.py)
add_test(NAME cone_mixing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cone_mixing.py)
add_test(NAME live_line_mixing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_line_mixing.py)
add_test(NAME live_line_paint_memo
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_line_paint_memo.py)
add_test(NAME brush_shared_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_shared_settings.py)
add_test(NAME brush_spray
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_spray.py)
add_test(NAME brush_replace
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_replace.py)
add_test(NAME brush_panel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_panel.py)
add_test(NAME brushes_shipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brushes_shipped.py)
add_test(NAME brush_presets
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_presets.py)
add_test(NAME taper_shapes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_taper_shapes.py)
add_test(NAME fitted_upgrade
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fitted_upgrade.py)
add_test(NAME brush_pad
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_pad.py)
add_test(NAME draw_last
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_last.py)
add_test(NAME brush_hardness
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_hardness.py)
add_test(NAME brush_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_settings.py)
add_test(NAME drivers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drivers.py)
add_test(NAME drivers_expressions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drivers_expressions.py)
add_test(NAME drivers_structure
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drivers_structure.py)
add_test(NAME drivers_rig
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drivers_rig.py)
add_test(NAME mcp_projects
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mcp_projects.py)
add_test(NAME mask_line_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_line_ends.py)
add_test(NAME mask_line_ends_clear
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_line_ends_clear.py)
add_test(NAME delete_shapes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_delete_shapes.py)
add_test(NAME parent_bone_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_parent_bone_deform.py)
add_test(NAME resolution_link
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_resolution_link.py)
add_test(NAME flip_name
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_flip_name.py)
add_test(NAME symmetrize_by_folder
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_by_folder.py)
add_test(NAME symmetrize_by_side
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_by_side.py)
add_test(NAME symmetrize_uneven_hung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_uneven_hung.py)
add_test(NAME symmetrize_own_wind
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_own_wind.py)
add_test(NAME symmetrize_keep_partner_frames
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_keep_partner_frames.py)
add_test(NAME spring_hung_group_turning
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_spring_hung_group_turning.py)
add_test(NAME layer_symmetrize
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_symmetrize.py)
add_test(NAME make_segment_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_make_segment_points.py)
add_test(NAME copies_under_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copies_under_deform.py)
add_test(NAME boolean_modifier
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_boolean_modifier.py)
add_test(NAME modifier_apply
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_modifier_apply.py)
add_test(NAME point_groups
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_groups.py)
add_test(NAME bevel_modifier
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bevel_modifier.py)
add_test(NAME row_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_row_keys.py)
add_test(NAME keep_poses
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_poses.py)
add_test(NAME mask_combine
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_combine.py)
add_test(NAME render_svg
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_render_svg.py)
add_test(NAME export_taper_stretched
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_export_taper_stretched.py)
add_test(NAME export_pdf
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_export_pdf.py)
add_test(NAME follow_point
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_follow_point.py)
add_test(NAME follow_point_modes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_follow_point_modes.py)
add_test(NAME follow_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_follow_deform.py)
add_test(NAME nested_bone_groups
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_nested_bone_groups.py)
add_test(NAME follow_point_stress
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_follow_point_stress.py)
add_test(NAME annotations
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_annotations.py)
add_test(NAME bone_name_brackets
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_name_brackets.py)
add_test(NAME bone_hung_from_knob
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_hung_from_knob.py)
add_test(NAME bone_copy_hung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_copy_hung.py)
add_test(NAME bone_move_options
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_move_options.py)
add_test(NAME link_data
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_link_data.py)
add_test(NAME bone_outer_parent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_outer_parent.py)
add_test(NAME weight_tools_active
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_weight_tools_active.py)
add_test(NAME parent_bone_weights
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_parent_bone_weights.py)
add_test(NAME parent_keep_animation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_parent_keep_animation.py)
add_test(NAME weight_keep_animation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_weight_keep_animation.py)
add_test(NAME point_slide COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_slide.py)
add_test(NAME clear_options
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_clear_options.py)
add_test(NAME smooth_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_smooth_points.py)
add_test(NAME layer_mirror
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_mirror.py)
add_test(NAME action_mirror
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_mirror.py)
add_test(NAME action_bones_nested
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_bones_nested.py)
add_test(NAME controller
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller.py)
add_test(NAME controller_edges
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_edges.py)
add_test(NAME controller_link_open
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_link_open.py)
add_test(NAME action_panel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_panel.py)
add_test(NAME action_panel_edges
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_panel_edges.py)
add_test(NAME controller_spots
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_spots.py)
add_test(NAME group_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_group_deform.py)
add_test(NAME deform_drag
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_drag.py)
add_test(NAME mesh_envelope
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mesh_envelope.py)
add_test(NAME mesh_envelope_stress
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mesh_envelope_stress.py)
add_test(NAME fill_crossing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_crossing.py)
add_test(NAME deform_point_edit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_point_edit.py)
add_test(NAME deform_settle_squashed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_settle_squashed.py)
add_test(NAME keep_animation_squashed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_animation_squashed.py)
add_test(NAME mask_areas
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_areas.py)
add_test(NAME curve_deform_robust
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_curve_deform_robust.py)
add_test(NAME curve_deform_part
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_curve_deform_part.py)
add_test(NAME mesh_smooth
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mesh_smooth.py)
add_test(NAME separate
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_separate.py)
add_test(NAME mirror_ops
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_ops.py)
add_test(NAME mirror_new_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_new_layer.py)
add_test(NAME mirror_saved
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_saved.py)
add_test(NAME brush_inputs
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_inputs.py)
add_test(NAME guide_follow
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_guide_follow.py)
add_test(NAME wobble_filter
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_wobble_filter.py)
add_test(NAME tip_corners
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_corners.py)
add_test(NAME mirror_per_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_per_layer.py)
add_test(NAME mirror_draw
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_draw.py)
add_test(NAME masks_copy
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_masks_copy.py)
add_test(NAME copies_keep_own_flip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copies_keep_own_flip.py)
add_test(NAME copied_to_other_file
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copied_to_other_file.py)
add_test(NAME media_fit_camera
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media_fit_camera.py)
add_test(NAME snap
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_snap.py)
add_test(NAME shown_place
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shown_place.py)
add_test(NAME transform_panel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_transform_panel.py)
add_test(NAME library_files
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_library_files.py)
add_test(NAME layer_clipboard
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_clipboard.py)
add_test(NAME mask_cards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_cards.py)
add_test(NAME mask_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_guards.py)
add_test(NAME mask_hidden
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_hidden.py)
add_test(NAME placed_images
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_placed_images.py)
add_test(NAME alpha_masks_stencil
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_alpha_masks_stencil.py)
add_test(NAME layer_transforms_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_transforms_kept.py)
add_test(NAME empty_drawing_region
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_empty_drawing_region.py)
add_test(NAME picture_slots
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_picture_slots.py)
add_test(NAME alpha_mask_group_opacity
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_alpha_mask_group_opacity.py)
add_test(NAME mask_images_taken
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_images_taken.py)
add_test(NAME one_sample_direct
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_one_sample_direct.py)
add_test(NAME masks_under_masks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_masks_under_masks.py)
add_test(NAME under_lines_marked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_under_lines_marked.py)
add_test(NAME stamps_ahead
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stamps_ahead.py)
add_test(NAME depth_slots
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_depth_slots.py)
add_test(NAME partial_fine_lines
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_partial_fine_lines.py)
add_test(NAME zoom_images_reused
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_zoom_images_reused.py)
add_test(NAME mask_kinds
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_kinds.py)
add_test(NAME cut_tucked_under
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_tucked_under.py)
add_test(NAME alpha_mask_parts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_alpha_mask_parts.py)
add_test(NAME group_picture_updates
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_group_picture_updates.py)
add_test(NAME clip_to_layers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_clip_to_layers.py)
add_test(NAME clip_to_below
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_clip_to_below.py)
add_test(NAME mask_eye
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_eye.py)
add_test(NAME shape_color_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_color_keys.py)
add_test(NAME shape_card_spread
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_card_spread.py)
add_test(NAME mirror
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror.py)
add_test(NAME mask_cuts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_cuts.py)
add_test(NAME joint_patch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch.py)
add_test(NAME mask_lines_sliced
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_lines_sliced.py)
add_test(NAME handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_handles.py)
add_test(NAME animation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_animation.py)
add_test(NAME rigging
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rigging.py)
add_test(NAME weight_paint
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_weight_paint.py)
add_test(NAME multi_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_multi_layer.py)
add_test(NAME bone_editing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_editing.py)
add_test(NAME actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_actions.py)
add_test(NAME reference_move_once
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_move_once.py)
add_test(NAME action_outside_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_outside_keys.py)
add_test(NAME action_outside_hold
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_outside_hold.py)
add_test(NAME width_setup_floor
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_width_setup_floor.py)
add_test(NAME bone_drive_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_drive_actions.py)
add_test(NAME action_nested_groups
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_nested_groups.py)
add_test(NAME outer_parent_sizes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_outer_parent_sizes.py)
add_test(NAME line_bends_with_wire
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_bends_with_wire.py)
add_test(NAME action_bone_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_bone_actions.py)
add_test(NAME bone_constraints
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_constraints.py)
add_test(NAME ik_end
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_end.py)
add_test(NAME ik_pin_live_edit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_pin_live_edit.py)
add_test(NAME ik_motion_path
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_motion_path.py)
add_test(NAME ik_axes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_axes.py)
add_test(NAME bendy_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bendy_bones.py)
add_test(NAME move_bindings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_move_bindings.py)
add_test(NAME dynamics_squash
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_dynamics_squash.py)
add_test(NAME apply_rest_pose
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_apply_rest_pose.py)
add_test(NAME bone_follow_selection
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_follow_selection.py)
add_test(NAME setup_key_delete
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_setup_key_delete.py)
add_test(NAME limit_shape
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_limit_shape.py)
add_test(NAME copy_position
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copy_position.py)
add_test(NAME copy_constraints
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copy_constraints.py)
add_test(NAME look_at
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_look_at.py)
add_test(NAME live_dynamics
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_dynamics.py)
add_test(NAME push_bone
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_push_bone.py)
add_test(NAME only_bones_deforms
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_only_bones_deforms.py)
add_test(NAME timeline_unlisted_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_unlisted_keys.py)
add_test(NAME timeline_pins
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_pins.py)
add_test(NAME timeline_tree
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_tree.py)
add_test(NAME timeline_only_selected
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_only_selected.py)
add_test(NAME timeline_mouse
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_mouse.py)
add_test(NAME timeline_filters
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_filters.py)
add_test(NAME timeline_unkeyed_rows
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_unkeyed_rows.py)
add_test(NAME timeline_navigation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_navigation.py)
add_test(NAME brush_size_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_size_keys.py)
add_test(NAME timeline_stripes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_stripes.py)
add_test(NAME remote_control
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_remote_control.py)
add_test(NAME auto_key_options
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_auto_key_options.py)
add_test(NAME edit_descendants
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_descendants.py)
add_test(NAME timeline_selected_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_selected_points.py)
add_test(NAME timeline_pick_open
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_pick_open.py)
add_test(NAME timeline_nothing_selected
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_nothing_selected.py)
add_test(NAME timeline_picked_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_picked_layer.py)
add_test(NAME old_key_together_files
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_old_key_together_files.py)
add_test(NAME sculpt_toggle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sculpt_toggle.py)
add_test(NAME bone_relations
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_relations.py)
add_test(NAME fla_import
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fla_import.py)
add_test(NAME xfl_tweens
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_xfl_tweens.py)
add_test(NAME xfl_symbols
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_xfl_symbols.py)
add_test(NAME fla_sound
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fla_sound.py)
add_test(NAME xfl_import
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_xfl_import.py)
add_test(NAME fill_holes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_holes.py)
add_test(NAME text_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_layer.py)
add_test(NAME text_no_auto_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_no_auto_key.py)
add_test(NAME tool_frames
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tool_frames.py)
add_test(NAME layer_shear
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_shear.py)
add_test(NAME cage_transform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cage_transform.py)
add_test(NAME grid
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_grid.py)
add_test(NAME fill_loop
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_loop.py)
add_test(NAME gradient_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_guards.py)
add_test(NAME gradient_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_layer.py)
add_test(NAME extrude_branch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_extrude_branch.py)
add_test(NAME statistics
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_statistics.py)
add_test(NAME undo_goes_to_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_undo_goes_to_frame.py)
add_test(NAME edit_pose
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_pose.py)
add_test(NAME edit_frame_zero
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_frame_zero.py)
add_test(NAME edit_mode_steps
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_mode_steps.py)
add_test(NAME frames_every_drawing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frames_every_drawing.py)
add_test(NAME edit_drawing_default
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edit_drawing_default.py)
add_test(NAME frame_by_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_by_frame.py)
add_test(NAME frame_groups
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_groups.py)
add_test(NAME frame_rig
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_rig.py)
add_test(NAME edits_keep_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edits_keep_actions.py)
add_test(NAME rig_copies_and_rests
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rig_copies_and_rests.py)
add_test(NAME mirror_point_tools
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_point_tools.py)
add_test(NAME paste_mask_areas
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_mask_areas.py)
add_test(NAME paste_shapes_other_bones_way
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_shapes_other_bones_way.py)
add_test(NAME paste_between_files
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_between_files.py)
add_test(NAME frame_convert
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_convert.py)
add_test(NAME undo_sharing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_undo_sharing.py)
add_test(NAME select_parent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_select_parent.py)
add_test(NAME media_no_auto_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media_no_auto_key.py)
add_test(NAME sculpt
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sculpt.py)
add_test(NAME decimate_curve
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_decimate_curve.py)
add_test(NAME timing_curve
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timing_curve.py)
add_test(NAME timing_robust
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timing_robust.py)
add_test(NAME sculpt_dyntopo
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sculpt_dyntopo.py)
add_test(NAME sculpt_collapse
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sculpt_collapse.py)
add_test(NAME sculpt_posed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sculpt_posed.py)
add_test(NAME onion_skins
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_onion_skins.py)
add_test(NAME onion_faded
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_onion_faded.py)
add_test(NAME motion_paths
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_paths.py)
add_test(NAME play_from_past_the_end
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_play_from_past_the_end.py)
add_test(NAME preview_range
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_preview_range.py)
add_test(NAME motion_path_corners
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_corners.py)
add_test(NAME motion_path_straighten
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_straighten.py)
add_test(NAME motion_path_tool
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_tool.py)
add_test(NAME key_header_path
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_key_header_path.py)
add_test(NAME pin_scale_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pin_scale_shown.py)
add_test(NAME pin_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pin_bones.py)
add_test(NAME controller_knob
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_knob.py)
add_test(NAME controller_knob_stays
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_knob_stays.py)
add_test(NAME controller_knob_in_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_knob_in_action.py)
add_test(NAME controller_knob_order
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_knob_order.py)
add_test(NAME controller_contain
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_contain.py)
add_test(NAME controller_side_timing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_side_timing.py)
add_test(NAME controller_constraints
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_constraints.py)
add_test(NAME controller_look_from
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_look_from.py)
add_test(NAME drag_settles_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drag_settles_actions.py)
add_test(NAME autokey_off_held
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_autokey_off_held.py)
add_test(NAME sweep_key_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sweep_key_guards.py)
add_test(NAME sweep_path_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sweep_path_guards.py)
add_test(NAME sweep_fuzz_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sweep_fuzz_guards.py)
add_test(NAME timeline_copy_paste
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_copy_paste.py)
add_test(NAME action_menu
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_action_menu.py)
add_test(NAME controller_robust
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_robust.py)
add_test(NAME motion_path_robust
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_robust.py)
add_test(NAME motion_path_pupil
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_pupil.py)
add_test(NAME bone_drag_followers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_drag_followers.py)
add_test(NAME springs_settle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_springs_settle.py)
add_test(NAME dynamics_bake_controller
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_dynamics_bake_controller.py)
add_test(NAME layer_move_rebind
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_move_rebind.py)
add_test(NAME noop_ops
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_noop_ops.py)
add_test(NAME paste_keys_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_keys_points.py)
add_test(NAME frame_visit_order
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_visit_order.py)
add_test(NAME path_key_add_dots
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_path_key_add_dots.py)
add_test(NAME shape_loop
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_loop.py)
add_test(NAME path_timing_threes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_path_timing_threes.py)
add_test(NAME handles_align_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_handles_align_keys.py)
add_test(NAME clear_handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_clear_handles.py)
add_test(NAME profile
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_profile.py)
add_test(NAME drag_costs
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drag_costs.py)
add_test(NAME deform_speed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_speed.py)
add_test(NAME selected_stretch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_selected_stretch.py)
add_test(NAME motion_path_pick
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_pick.py)
add_test(NAME motion_path_handle_pick
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_handle_pick.py)
add_test(NAME ik_keep_angle_hung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_keep_angle_hung.py)
add_test(NAME ik_path_key_convert
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_path_key_convert.py)
add_test(NAME motion_path_controls
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_controls.py)
add_test(NAME motion_path_control_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_control_actions.py)
add_test(NAME motion_path_select_linked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_select_linked.py)
add_test(NAME motion_path_stretch_reset
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_stretch_reset.py)
add_test(NAME motion_path_timing_brushes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_timing_brushes.py)
add_test(NAME motion_path_edit_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_edit_layer.py)
add_test(NAME timing_chart_rows
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timing_chart_rows.py)
add_test(NAME frame_last_noop
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_last_noop.py)
add_test(NAME layer_symmetrize_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_symmetrize_keys.py)
add_test(NAME symmetrize_bone_group
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_bone_group.py)
add_test(NAME select_box_kind
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_select_box_kind.py)
add_test(NAME bone_pick_deselects_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_pick_deselects_points.py)
add_test(NAME bone_drag
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_drag.py)
add_test(NAME bone_attach
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_attach.py)
add_test(NAME mirror_x_constraints
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_x_constraints.py)
add_test(NAME children_put_back
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_children_put_back.py)
add_test(NAME bone_stretch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_stretch.py)
add_test(NAME inherit_stretch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_inherit_stretch.py)
add_test(NAME unkeyed_edits_stay
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_unkeyed_edits_stay.py)
add_test(NAME unkeyed_size_stays
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_unkeyed_size_stays.py)
add_test(NAME bone_head_tail
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_head_tail.py)
add_test(NAME joint_patch_outline
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_joint_patch_outline.py)
add_test(NAME parent_bone_any_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_parent_bone_any_frame.py)
add_test(NAME bone_group_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_group_deform.py)
add_test(NAME deform_handle_drag_corner
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_handle_drag_corner.py)
add_test(NAME cage_reference_resample
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cage_reference_resample.py)
add_test(NAME armature_card
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_armature_card.py)
add_test(NAME armature_above_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_armature_above_deform.py)
add_test(NAME reference_deform_loop
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_deform_loop.py)
add_test(NAME reference_keeps_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_keeps_shown.py)
add_test(NAME bone_curve_point_drag
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_curve_point_drag.py)
add_test(NAME apply_rest_curve
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_apply_rest_curve.py)
add_test(NAME cancel_changes_nothing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cancel_changes_nothing.py)
add_test(NAME reach_paste_clip
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reach_paste_clip.py)
add_test(NAME dynamics_end_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_dynamics_end_frame.py)
add_test(NAME bone_tab_drawing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_tab_drawing.py)
add_test(NAME controller_step_end
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_step_end.py)
add_test(NAME timeline_switch_row
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_switch_row.py)
add_test(NAME timeline_layer_props_row
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_layer_props_row.py)
add_test(NAME motion_path_key_to_control
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_key_to_control.py)
add_test(NAME motion_path_sculpt
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_sculpt.py)
add_test(NAME motion_path_control_handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_control_handles.py)
add_test(NAME motion_path_control_edge
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_control_edge.py)
add_test(NAME motion_path_knob_fix_offsets
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_knob_fix_offsets.py)
add_test(NAME motion_path_line_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_line_actions.py)
add_test(NAME motion_path_on_path
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_on_path.py)
add_test(NAME motion_path_on_path_fast
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_on_path_fast.py)
add_test(NAME rest_edits_keep_poses
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rest_edits_keep_poses.py)
add_test(NAME closed_line_reach
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_closed_line_reach.py)
add_test(NAME on_path_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_on_path_keys.py)
add_test(NAME motion_path_point_actions_fast
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_point_actions_fast.py)
add_test(NAME motion_path_sweep_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_sweep_guards.py)
add_test(NAME aligned_handle_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_aligned_handle_keys.py)
add_test(NAME sweep_rig_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sweep_rig_guards.py)
add_test(NAME timeline_key_moves
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_key_moves.py)
add_test(NAME motion_path_offsets_other_paths
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_offsets_other_paths.py)
add_test(NAME motion_path_key_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_key_ends.py)
add_test(NAME motion_path_edit_split
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_edit_split.py)
add_test(NAME motion_path_dots_grab
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_dots_grab.py)
add_test(NAME motion_path_smooth_line
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_smooth_line.py)
add_test(NAME timeline_summary_merge
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_summary_merge.py)
add_test(NAME timeline_chain
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_chain.py)
add_test(NAME timeline_clear
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_clear.py)
add_test(NAME motion_path_copy_paste
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_copy_paste.py)
add_test(NAME motion_path_paste_on_path
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_paste_on_path.py)
add_test(NAME motion_path_paste_kinds
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_paste_kinds.py)
add_test(NAME motion_path_setup_handle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_setup_handle.py)
add_test(NAME motion_path_own_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_own_keys.py)
add_test(NAME motion_path_own_motion
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_own_motion.py)
add_test(NAME auto_freeze_knob
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_auto_freeze_knob.py)
add_test(NAME motion_path_still_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_still_action.py)
add_test(NAME motion_path_places
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_places.py)
add_test(NAME motion_path_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_kept.py)
add_test(NAME motion_path_from_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_from_keys.py)
add_test(NAME motion_path_one
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_one.py)
add_test(NAME motion_path_one_picks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_one_picks.py)
add_test(NAME bone_fix_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_names.py)
add_test(NAME controller_side_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_side_guards.py)
add_test(NAME sweep_timeline_guards
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sweep_timeline_guards.py)
add_test(NAME controller_box_show
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_box_show.py)
add_test(NAME motion_path_fix_line
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_fix_line.py)
add_test(NAME motion_path_edit_fast
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_edit_fast.py)
add_test(NAME overlay_colors
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_overlay_colors.py)
add_test(NAME point_drag
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_drag.py)
add_test(NAME motion_path_start
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_start.py)
add_test(NAME motion_path_handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_handles.py)
add_test(NAME motion_path_brushes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_brushes.py)
add_test(NAME motion_path_edit_speed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_edit_speed.py)
add_test(NAME motion_path_timing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_timing.py)
add_test(NAME motion_path_timing_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_timing_kept.py)
add_test(NAME timing_interpolation_clipboard
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timing_interpolation_clipboard.py)
add_test(NAME stretch_sync
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stretch_sync.py)
add_test(NAME stretch_pick_hidden_path
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stretch_pick_hidden_path.py)
add_test(NAME motion_path_tool_toggle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_tool_toggle.py)
add_test(NAME window_slider_pick
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_slider_pick.py)
add_test(NAME stretch_pick_any_row
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stretch_pick_any_row.py)
add_test(NAME motion_path_pupil_offsets
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_pupil_offsets.py)
add_test(NAME motion_path_timing_slide
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_timing_slide.py)
add_test(NAME motion_path_picks_traced
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_picks_traced.py)
add_test(NAME rest_keeps_animation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rest_keeps_animation.py)
add_test(NAME pose_other_character
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_other_character.py)
add_test(NAME pose_clipboard
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_clipboard.py)
add_test(NAME pose_paste_setup
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_paste_setup.py)
add_test(NAME controller_spots_range
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_spots_range.py)
add_test(NAME bone_duplicate_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_duplicate_keys.py)
add_test(NAME bone_duplicate_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_duplicate_actions.py)
add_test(NAME bone_own_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_own_actions.py)
add_test(NAME line_pick
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_pick.py)
add_test(NAME bone_drag_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_drag_points.py)
add_test(NAME drawing_stretch_add
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drawing_stretch_add.py)
add_test(NAME points_panel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_points_panel.py)
add_test(NAME pose_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_frame.py)
add_test(NAME move_to_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_move_to_layer.py)
add_test(NAME move_to_group
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_move_to_group.py)
add_test(NAME clear_sub_group_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_clear_sub_group_bones.py)
add_test(NAME knob_distance_copies
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_knob_distance_copies.py)
add_test(NAME knob_distance
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_knob_distance.py)
add_test(NAME move_bones_and_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_move_bones_and_points.py)
add_test(NAME pose_library
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_library.py)
add_test(NAME paste_flipped_partner
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_flipped_partner.py)
add_test(NAME pose_paste_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_paste_flipped.py)
add_test(NAME preferences
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_preferences.py)
add_test(NAME icon_parts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_icon_parts.py)
add_test(NAME theme_check
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_check.py)
add_test(NAME theme_starting_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_starting_points.py)
add_test(NAME theme_import
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_import.py)
add_test(NAME theme_presets
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_presets.py)
add_test(NAME theme_default
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_default.py)
add_test(NAME theme_kinds
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_kinds.py)
add_test(NAME bone_row_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_row_actions.py)
add_test(NAME odd_options
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_odd_options.py)
add_test(NAME export_left_out
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_export_left_out.py)
add_test(NAME strokes_on_scaled_layers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_strokes_on_scaled_layers.py)
add_test(NAME undo_keeps_folds
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_undo_keeps_folds.py)
add_test(NAME pick_cut_away
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pick_cut_away.py)
add_test(NAME draw_order_past_rules
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_order_past_rules.py)
add_test(NAME ripple_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ripple_keys.py)
add_test(NAME text_emoji
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_emoji.py)
add_test(NAME paste_keeps_links
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paste_keeps_links.py)
add_test(NAME media_found_again
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media_found_again.py)
add_test(NAME media_clip_cuts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media_clip_cuts.py)
add_test(NAME layer_moves_keep_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_moves_keep_bones.py)
add_test(NAME damaged_fields
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_damaged_fields.py)
add_test(NAME draw_arg_order
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_arg_order.py)
add_test(NAME timeline_header_icons
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_header_icons.py)
add_test(NAME timeline_key_pictures
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_key_pictures.py)
add_test(NAME timeline_bent_wave
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_bent_wave.py)
add_test(NAME color_rules
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_color_rules.py)
add_test(NAME ui_colors
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ui_colors.py)
add_test(NAME theme_area_greys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_area_greys.py)
add_test(NAME font_caps_centred
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_font_caps_centred.py)
add_test(NAME font_weight_spacing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_font_weight_spacing.py)
add_test(NAME font_hinting
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_font_hinting.py)
add_test(NAME theme_accent_checks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_theme_accent_checks.py)
add_test(NAME icon_colors
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_icon_colors.py)
add_test(NAME key_whole_drawing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_key_whole_drawing.py)
add_test(NAME key_whole_drawing_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_key_whole_drawing_actions.py)
add_test(NAME key_whole_shown_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_key_whole_shown_frame.py)
add_test(NAME key_whole_new_point
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_key_whole_new_point.py)
add_test(NAME timeline_path_picks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_path_picks.py)
add_test(NAME bone_turn_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_turn_actions.py)
add_test(NAME bone_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fixes.py)
add_test(NAME bone_fix_edges
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_edges.py)
add_test(NAME bone_fix_keep_poses
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_keep_poses.py)
add_test(NAME bone_actions_tab
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_actions_tab.py)
add_test(NAME properties_long_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_properties_long_names.py)
add_test(NAME bone_fix_replace
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_replace.py)
add_test(NAME bone_fix_one_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_one_frame.py)
add_test(NAME bone_fix_side_length
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_side_length.py)
add_test(NAME bone_fix_points_locked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_fix_points_locked.py)
add_test(NAME motion_path_key_menu
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_key_menu.py)
add_test(NAME breakdown_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_breakdown_keys.py)
add_test(NAME time_together
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_time_together.py)
add_test(NAME motion_path_edit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_motion_path_edit.py)
add_test(NAME subdivide
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_subdivide.py)
add_test(NAME envelope_hook
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_hook.py)
add_test(NAME envelope_seamless
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_seamless.py)
add_test(NAME envelope_methods
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_methods.py)
add_test(NAME envelope_even_spacing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_even_spacing.py)
add_test(NAME envelope_blended_line
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_blended_line.py)
add_test(NAME round_line_seen_width
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_round_line_seen_width.py)
add_test(NAME envelope_retired
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_retired.py)
add_test(NAME deform_show_mesh
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_show_mesh.py)
add_test(NAME envelope_reach
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_envelope_reach.py)
add_test(NAME mesh_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mesh_points.py)
add_test(NAME shape_clipboard
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_clipboard.py)
add_test(NAME follow_limit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_follow_limit.py)
add_test(NAME resample_self
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_resample_self.py)
add_test(NAME resample_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_resample_deform.py)
add_test(NAME deform_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_kept.py)
add_test(NAME curve_deform_stress
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_curve_deform_stress.py)
add_test(NAME layers_auto_focus
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layers_auto_focus.py)
add_test(NAME bone_layer_select_all
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_layer_select_all.py)
add_test(NAME deform_shared_parent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_shared_parent.py)
add_test(NAME viewport_shading
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_viewport_shading.py)
add_test(NAME local_view_viewports
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_local_view_viewports.py)
add_test(NAME wireframe_view
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_wireframe_view.py)
add_test(NAME solid_shading
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_solid_shading.py)
add_test(NAME inside_stroke_edge
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_inside_stroke_edge.py)
add_test(NAME traced_zoom_width
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_zoom_width.py)
add_test(NAME partial_render
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_partial_render.py)
add_test(NAME partial_masks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_partial_masks.py)
add_test(NAME refused_whole
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_refused_whole.py)
add_test(NAME frame_cache
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_frame_cache.py)
add_test(NAME camera_detail
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_camera_detail.py)
add_test(NAME detail_legacy
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_detail_legacy.py)
add_test(NAME canvas_rest
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_canvas_rest.py)
add_test(NAME camera_view
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_camera_view.py)
add_test(NAME gradient_view_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_view_kept.py)
add_test(NAME gradient_paint
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_paint.py)
add_test(NAME brushed_lines_prepared
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brushed_lines_prepared.py)
add_test(NAME thickness_few_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_thickness_few_points.py)
add_test(NAME thickness_redrawn
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_thickness_redrawn.py)
add_test(NAME render_target_pool
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_render_target_pool.py)
add_test(NAME line_align_shared
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_align_shared.py)
add_test(NAME camera_quality
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_camera_quality.py)
add_test(NAME thin_line_weight
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_thin_line_weight.py)
add_test(NAME render_stats
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_render_stats.py)
add_test(NAME deform_stress
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_deform_stress.py)
add_test(NAME vector_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_vector_deform.py)
add_test(NAME weights_keep_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_weights_keep_actions.py)
add_test(NAME keep_animation_edited_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_animation_edited_action.py)
add_test(NAME weights_menu
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_weights_menu.py)
add_test(NAME keys_ignore_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keys_ignore_bones.py)
add_test(NAME proportional_editing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_proportional_editing.py)
add_test(NAME references
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_references.py)
add_test(NAME bone_shapes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_shapes.py)
add_test(NAME point_over_handle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_over_handle.py)
add_test(NAME handles_shown_bent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_handles_shown_bent.py)
add_test(NAME sweep_handles_collections
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sweep_handles_collections.py)
add_test(NAME mirror_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_points.py)
add_test(NAME keyed_here
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keyed_here.py)
add_test(NAME interpolation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_interpolation.py)
add_test(NAME bezier_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bezier_keys.py)
add_test(NAME reference_bends_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_bends_kept.py)
add_test(NAME reference_action_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_action_bones.py)
add_test(NAME reference_keeps_drivers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_keeps_drivers.py)
add_test(NAME reference_points_land
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_points_land.py)
add_test(NAME reference_group_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_group_deform.py)
add_test(NAME reference_edges
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_edges.py)
add_test(NAME draw_order
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_order.py)
add_test(NAME blend_over_page
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_blend_over_page.py)
add_test(NAME layer_blend_mode
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_blend_mode.py)
add_test(NAME shape_covers_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_covers_points.py)
add_test(NAME shape_kept_on_delete
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_kept_on_delete.py)
add_test(NAME line_align
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_align.py)
add_test(NAME line_align_pair
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_align_pair.py)
add_test(NAME edits_in_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_edits_in_action.py)
add_test(NAME copies_carry_it
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copies_carry_it.py)
add_test(NAME left_unfinished
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_left_unfinished.py)
add_test(NAME new_key_settings_stay_new
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_new_key_settings_stay_new.py)
add_test(NAME let_go_of
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_let_go_of.py)
add_test(NAME drags_put_back
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drags_put_back.py)
add_test(NAME drawn_as_it_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drawn_as_it_ends.py)
add_test(NAME script_missing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_script_missing.py)
add_test(NAME finished_first
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_finished_first.py)
add_test(NAME window_picks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_picks.py)
add_test(NAME window_main_area_closes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_main_area_closes.py)
add_test(NAME window_areas
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_areas.py)
add_test(NAME window_file_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_file_names.py)
add_test(NAME window_move_clicks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_move_clicks.py)
add_test(NAME pen_finds_its_line
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pen_finds_its_line.py)
add_test(NAME window_timeline_fields
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_timeline_fields.py)
add_test(NAME window_start_cursor
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_start_cursor.py)
add_test(NAME window_waiting_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_waiting_keys.py)
add_test(NAME window_lets_go
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_lets_go.py)
add_test(NAME bones_rehung
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bones_rehung.py)
add_test(NAME links_and_names_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_links_and_names_kept.py)
add_test(NAME said_and_saved
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_said_and_saved.py)
add_test(NAME picks_pins_applied
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_picks_pins_applied.py)
add_test(NAME mask_cuts_and_grow
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mask_cuts_and_grow.py)
add_test(NAME window_popovers_prefs
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_popovers_prefs.py)
add_test(NAME window_picks_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_picks_shown.py)
add_test(NAME window_path_presses
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_path_presses.py)
add_test(NAME window_waits_and_asks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_waits_and_asks.py)
add_test(NAME window_put_back
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_put_back.py)
add_test(NAME window_contrast_picked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_contrast_picked.py)
add_test(NAME window_copies
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_copies.py)
add_test(NAME hidden_shape_in_mask_group
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_hidden_shape_in_mask_group.py)
add_test(NAME links_and_keys_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_links_and_keys_kept.py)
add_test(NAME switch_in_switch
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_in_switch.py)
add_test(NAME references_go_on
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_references_go_on.py)
add_test(NAME copies_let_go_quickly
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copies_let_go_quickly.py)
add_test(NAME copies_let_go_show_the_same
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_copies_let_go_show_the_same.py)
add_test(NAME poses_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_poses_kept.py)
add_test(NAME steps_across_frames
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_steps_across_frames.py)
add_test(NAME recover_moved_media
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_recover_moved_media.py)
add_test(NAME mirror_fbf_handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_fbf_handles.py)
add_test(NAME mirror_convert
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_convert.py)
add_test(NAME aligned_stamps_even
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_aligned_stamps_even.py)
add_test(NAME bezier_fit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bezier_fit.py)
add_test(NAME switch_layer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_layer.py)
add_test(NAME local_view_new_layers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_local_view_new_layers.py)
add_test(NAME opened_after_picks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_opened_after_picks.py)
add_test(NAME switch_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_bones.py)
add_test(NAME mirror_paint_follows
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_paint_follows.py)
add_test(NAME cut_edit_frame_zero_sides
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_edit_frame_zero_sides.py)
add_test(NAME cut_edit_frame_zero_bent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_edit_frame_zero_bent.py)
add_test(NAME cut_in_replace_fix
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cut_in_replace_fix.py)
add_test(NAME fill_bucket_edit_frame_zero
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_bucket_edit_frame_zero.py)
add_test(NAME gradient_stop_bent
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_stop_bent.py)
add_test(NAME children_kept_no_stray_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_children_kept_no_stray_keys.py)
add_test(NAME keep_poses_own_angle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_poses_own_angle.py)
add_test(NAME unlink_one_number_rest
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_unlink_one_number_rest.py)
add_test(NAME one_number_link_insert_key
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_one_number_link_insert_key.py)
add_test(NAME link_to_point
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_link_to_point.py)
add_test(NAME subdivide_side_child
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_subdivide_side_child.py)
add_test(NAME named_by_number
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_named_by_number.py)
add_test(NAME posed_copies
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_posed_copies.py)
add_test(NAME open_action_with_driver
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_open_action_with_driver.py)
add_test(NAME switch_same_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_same_names.py)
add_test(NAME switch_shelf
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_shelf.py)
add_test(NAME layers_only_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layers_only_shown.py)
add_test(NAME snapping
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_snapping.py)
add_test(NAME shelf_row_pins
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shelf_row_pins.py)
add_test(NAME links_let_go
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_links_let_go.py)
add_test(NAME drivers_stay
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drivers_stay.py)
add_test(NAME keep_animation_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_animation_fixes.py)
add_test(NAME keep_animation_frames
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_keep_animation_frames.py)
add_test(NAME window_playing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_playing.py)
add_test(NAME text_two_viewports
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_two_viewports.py)
add_test(NAME ik_path_key_delete
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_path_key_delete.py)
add_test(NAME ik_path_timing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_path_timing.py)
add_test(NAME ik_path_in_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ik_path_in_action.py)
add_test(NAME window_several_brushes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_several_brushes.py)
add_test(NAME window_keys_let_go
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_keys_let_go.py)
add_test(NAME window_brush_given_up
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_brush_given_up.py)
add_test(NAME window_preferences_undo
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_preferences_undo.py)
add_test(NAME reference_materials
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_materials.py)
add_test(NAME reference_long_cycle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_long_cycle.py)
add_test(NAME reference_timing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_timing.py)
add_test(NAME reference_frames
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_frames.py)
add_test(NAME reference_given_up
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_reference_given_up.py)
add_test(NAME pinned_hand_later_poses
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_hand_later_poses.py)
add_test(NAME pinned_foot_angle
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_foot_angle.py)
add_test(NAME pinned_hand_spring
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_hand_spring.py)
add_test(NAME pinned_hand_mirror_x
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_hand_mirror_x.py)
add_test(NAME pinned_hand_body_moved
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pinned_hand_body_moved.py)
add_test(NAME box_constrained_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_box_constrained_bones.py)
add_test(NAME hung_bones_edited
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_hung_bones_edited.py)
add_test(NAME hung_bone_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_hung_bone_keys.py)
add_test(NAME hung_bones_first_look
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_hung_bones_first_look.py)
add_test(NAME bake_keeps_motion
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bake_keeps_motion.py)
add_test(NAME text_tab_picked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_tab_picked.py)
add_test(NAME two_viewports
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_two_viewports.py)
add_test(NAME two_timelines
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_two_timelines.py)
add_test(NAME two_timeline_charts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_two_timeline_charts.py)
add_test(NAME springs_outer_actions
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_springs_outer_actions.py)
add_test(NAME springs_by_frame
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_springs_by_frame.py)
add_test(NAME text_typed
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_text_typed.py)
add_test(NAME window_layer_menus
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_layer_menus.py)
add_test(NAME window_rotate_flipped
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_rotate_flipped.py)
add_test(NAME window_spent_press
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_spent_press.py)
add_test(NAME window_several_picked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_several_picked.py)
add_test(NAME mirror_new_things
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_new_things.py)
add_test(NAME mirror_joined_lines
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_joined_lines.py)
add_test(NAME mirror_drawn_as_it_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mirror_drawn_as_it_ends.py)
add_test(NAME window_typed_then_used
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_typed_then_used.py)
add_test(NAME window_typed_then_clicked
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_typed_then_clicked.py)
add_test(NAME apply_rest_whole
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_apply_rest_whole.py)
add_test(NAME timeline_filter_hides
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_filter_hides.py)
add_test(NAME window_drag_starts
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_window_drag_starts.py)
add_test(NAME two_way_links
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_two_way_links.py)
add_test(NAME switch_link_in_action
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_link_in_action.py)
add_test(NAME switch_own_drawing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_own_drawing.py)
add_test(NAME linked_switch_copies
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_linked_switch_copies.py)
add_test(NAME switch_link_copies
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_link_copies.py)
add_test(NAME switch_links
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_links.py)
add_test(NAME switch_still
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_switch_still.py)
add_test(NAME duplicate_stress
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_duplicate_stress.py)
add_test(NAME bone_turn_snap
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_turn_snap.py)
add_test(NAME relative_links
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_relative_links.py)
add_test(NAME subdivide_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_subdivide_points.py)
add_test(NAME pen_input
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pen_input.py)
add_test(NAME ink_stroke
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ink_stroke.py)
add_test(NAME preset_files
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_preset_files.py)
add_test(NAME draw_presets
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_presets.py)
add_test(NAME hold_to_shape
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_hold_to_shape.py)
add_test(NAME draw_size_nib
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_size_nib.py)
add_test(NAME point_opacity
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_opacity.py)
add_test(NAME line_widths_smooth
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_widths_smooth.py)
add_test(NAME added_points_keep_taper
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_added_points_keep_taper.py)
add_test(NAME point_width_stamps
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_width_stamps.py)
add_test(NAME pen_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pen_sweep_fixes.py)
add_test(NAME width_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_width_sweep_fixes.py)
add_test(NAME draw_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_sweep_fixes.py)
add_test(NAME live_line_pace
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_line_pace.py)
add_test(NAME live_line_kept
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_live_line_kept.py)
add_test(NAME paper_arrives_late
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_paper_arrives_late.py)
add_test(NAME long_line_stamps
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_long_line_stamps.py)
add_test(NAME pointer_track
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pointer_track.py)
add_test(NAME snap_bone_ends
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_snap_bone_ends.py)
add_test(NAME number_typing
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_number_typing.py)
add_test(NAME number_pen
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_number_pen.py)
add_test(NAME input_log
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_input_log.py)
add_test(NAME ipad
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ipad.py)
add_test(NAME draw_header_items
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_header_items.py)
# The iPad page's script parses (a syntax error leaves it at "Connecting to Open Animate" for good). Needs Node.js.
find_program(OANIM_NODE node)
if(OANIM_NODE)
  add_test(NAME ipad_page_syntax
    COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ipad_page_syntax.py)
else()
  message(STATUS "Node.js not found: the ipad_page_syntax test is left out")
endif()
# The iPad page's drawing engine: the app's C++ built for Safari with Emscripten (tools/build_web_engine.py, from EMSDK
# or ~/emsdk), into scripts/ipad/oa_engine.js and .wasm. Without Emscripten the page draws with the PC's lines only.
set(OANIM_EMSDK "$ENV{EMSDK}")
if(NOT OANIM_EMSDK)
  if(WIN32)
    set(OANIM_EMSDK "$ENV{USERPROFILE}/emsdk")
  else()
    set(OANIM_EMSDK "$ENV{HOME}/emsdk")
  endif()
endif()
if(EXISTS "${OANIM_EMSDK}/upstream/emscripten/emcc.py")
  add_custom_target(web_engine ALL
    COMMAND "${Python_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/build_web_engine.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Building the iPad page's drawing engine (WebAssembly)"
    VERBATIM)
  if(OANIM_NODE)
    add_test(NAME web_engine
      COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_web_engine.py)
    # (In a browser with no window; skips itself where there is none.)
    add_test(NAME ipad_page
      COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ipad_page.py)
  endif()
else()
  message(STATUS "Emscripten not found: the iPad page's engine isn't built, and the web_engine test is left out")
endif()
add_test(NAME timeline_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_sweep_fixes.py)
add_test(NAME rig_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_rig_sweep_fixes.py)
add_test(NAME fill_pen
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_pen.py)
add_test(NAME fill_paint
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_paint.py)
add_test(NAME fill_erase_anywhere
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fill_erase_anywhere.py)
add_test(NAME line_cut
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_cut.py)
add_test(NAME eraser_live
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_eraser_live.py)
add_test(NAME eraser_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_eraser_settings.py)
add_test(NAME masks
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_masks.py)
add_test(NAME materials
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_materials.py)
add_test(NAME cancel_redraws
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cancel_redraws.py)
add_test(NAME modal_cursor
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_modal_cursor.py)
add_test(NAME cursor_usual_pressure
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_cursor_usual_pressure.py)
add_test(NAME brush_outline
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_outline.py)
add_test(NAME draw_cursor
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_draw_cursor.py)
add_test(NAME eyedroppers
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_eyedroppers.py)
add_test(NAME layer_pick
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_pick.py)
add_test(NAME layer_selectable
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_selectable.py)
add_test(NAME ungroup
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_ungroup.py)
add_test(NAME bone_collections
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_collections.py)
add_test(NAME sub_group_collections
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sub_group_collections.py)
add_test(NAME timeline_sub_group_bones
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_sub_group_bones.py)
add_test(NAME controller_box_from_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_controller_box_from_keys.py)
add_test(NAME collections
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_collections.py)
add_test(NAME collection_list
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_collection_list.py)
add_test(NAME collection_row_menu
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_collection_row_menu.py)
add_test(NAME affected_by
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_affected_by.py)
add_test(NAME bone_transform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bone_transform.py)
add_test(NAME point_transform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_point_transform.py)
add_test(NAME symmetrize_knob
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_knob.py)
add_test(NAME symmetrize
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize.py)
add_test(NAME pose_paste_as
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_pose_paste_as.py)
add_test(NAME timeline_summary_shown
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_timeline_summary_shown.py)
add_test(NAME layer_bone_group_panel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_bone_group_panel.py)
add_test(NAME symmetrize_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_settings.py)
add_test(NAME symmetrize_match
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_match.py)
add_test(NAME symmetrize_patches
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_symmetrize_patches.py)
add_test(NAME workspace_rename
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_workspace_rename.py)
add_test(NAME workspaces
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_workspaces.py)
add_test(NAME view_settings
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_view_settings.py)
add_test(NAME gradient_shape_handles
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_shape_handles.py)
add_test(NAME gradient_stops_list
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_gradient_stops_list.py)
add_test(NAME layer_drag_drop
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_layer_drag_drop.py)
add_test(NAME properties_default_layout
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_properties_default_layout.py)
add_test(NAME properties_folds_per_tab
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_properties_folds_per_tab.py)
add_test(NAME selection_saved
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_selection_saved.py)
add_test(NAME camera
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_camera.py)
add_test(NAME transform_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_transform_points.py)
add_test(NAME media_early_start
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media_early_start.py)
add_test(NAME media
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_media.py)
add_test(NAME handle_zero_setup
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_handle_zero_setup.py)
add_test(NAME align_twice
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_align_twice.py)
add_test(NAME apply_rest_copy
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_apply_rest_copy.py)
add_test(NAME shape_tree
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_tree.py)
add_test(NAME sub_shape_lines
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_sub_shape_lines.py)
add_test(NAME turn_under_deform
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_turn_under_deform.py)
add_test(NAME line_on_itself
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_line_on_itself.py)
add_test(NAME connect_lines
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_connect_lines.py)
add_test(NAME trim_line_art
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_trim_line_art.py)
add_test(NAME header_scroll
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_header_scroll.py)
add_test(NAME display_scale
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_display_scale.py)
add_test(NAME checkbox_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_checkbox_names.py)
add_test(NAME shape_joins
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_shape_joins.py)
add_test(NAME traced_glaze_alone
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_glaze_alone.py)
add_test(NAME traced_paper_place
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_paper_place.py)
add_test(NAME traced_fewer_points
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_fewer_points.py)
add_test(NAME traced_stabilizer
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_stabilizer.py)
add_test(NAME traced_stamp_placement
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_stamp_placement.py)
add_test(NAME traced_pressure_fit
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_pressure_fit.py)
add_test(NAME traced_coverage_blend
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_coverage_blend.py)
add_test(NAME traced_coverage_blend_window
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_coverage_blend_window.py)
add_test(NAME lone_stamps
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_lone_stamps.py)
add_test(NAME stamp_shades
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_stamp_shades.py)
add_test(NAME tip_taps
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_taps.py)
add_test(NAME tip_taps_window
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_taps_window.py)
add_test(NAME brush_modes_gpu_window
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_modes_gpu_window.py)
add_test(NAME brush_grain_contrast
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_grain_contrast.py)
add_test(NAME traced_path_feel
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_traced_path_feel.py)
add_test(NAME tip_zoomed_in
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tip_zoomed_in.py)
add_test(NAME tool_pie
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_tool_pie.py)
add_test(NAME drawing_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_drawing_sweep_fixes.py)
add_test(NAME fix_path_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_fix_path_sweep_fixes.py)
add_test(NAME view_sweep_fixes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_view_sweep_fixes.py)
add_test(NAME colour_literals
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_colour_literals.py)
add_test(NAME brush_carried
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_carried.py)
add_test(NAME brush_packs
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_brush_packs.py)
add_test(NAME render_animation
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_render_animation.py)
add_test(NAME mac_keys
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_mac_keys.py)
add_test(NAME bug_report
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_bug_report.py)
add_test(NAME splash
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_splash.py)
add_test(NAME release_names
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_release_names.py)
add_test(NAME release_notes
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_release_notes.py)
add_test(NAME store_package
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_store_package.py)
add_test(NAME operator_options
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_operator_options.py)
add_test(NAME operator_search
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_operator_search.py)
add_test(NAME python_docs
  COMMAND OpenAnimate --background --python ${CMAKE_SOURCE_DIR}/tests/test_python_docs.py)

# These look for work spread over the threads, which a computer busy with other tests never shows.
set_tests_properties(motion_path_places motion_path_on_path_fast PROPERTIES RUN_SERIAL TRUE)

# An operator reading an option src/ops/op_options.cc doesn't list fails the test it runs in.
get_property(OANIM_TESTS DIRECTORY PROPERTY TESTS)
set_property(TEST ${OANIM_TESTS} APPEND PROPERTY ENVIRONMENT "OANIM_CHECK_OPTIONS=1")
