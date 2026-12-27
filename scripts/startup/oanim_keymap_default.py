"""The default keymap: every key the app starts with, as data.

Each entry is (keymap, operator idname, key, modifiers). Editor keymaps such as
"Viewport" are tried before "Window" when the mouse is over that editor.
"""

import oanim

KEYMAP = (
    ("Window", "ed.undo", "Z", {"ctrl": True}),
    # Up the layer tree: the group holding the active layer.
    ("Window", "layer.select_parent", "EQUAL", {}),
    ("Window", "ed.redo", "Z", {"ctrl": True, "shift": True}),
    ("Window", "wm.quit", "Q", {"ctrl": True}),
    ("Window", "render.render", "R", {"ctrl": True}),
    ("Window", "render.render", "F12", {}),
    ("Window", "render.render_animation", "F12", {"ctrl": True}),
    ("Window", "wm.search_operator", "F3", {}),
    # Files.
    ("Window", "wm.read_homefile", "N", {"ctrl": True}),
    ("Window", "wm.open_mainfile", "O", {"ctrl": True}),
    ("Window", "wm.save_mainfile", "S", {"ctrl": True}),
    ("Window", "wm.save_as_mainfile", "S", {"ctrl": True, "shift": True}),
    ("Window", "wm.save_incremental", "S", {"ctrl": True, "alt": True}),
    # Frames and playback.
    ("Window", "screen.animation_play", "SPACE", {}),
    ("Window", "screen.animation_play_reverse", "SPACE", {"ctrl": True, "shift": True}),
    ("Window", "screen.animation_play_path_range", "SPACE", {"alt": True}),
    ("Window", "screen.animation_cancel", "ESC", {}),
    ("Window", "screen.frame_offset_backward", "LEFT_ARROW", {}),
    ("Window", "screen.frame_offset_forward", "RIGHT_ARROW", {}),
    ("Window", "screen.frame_jump_start", "LEFT_ARROW", {"shift": True}),
    ("Window", "screen.frame_setup_toggle", "TAB", {}),
    ("Window", "screen.frame_jump_end", "RIGHT_ARROW", {"shift": True}),
    ("Window", "screen.keyframe_jump_prev", "DOWN_ARROW", {}),
    ("Window", "screen.keyframe_jump_next", "UP_ARROW", {}),
    ("Window", "screen.workspace_cycle_next", "PAGE_DOWN", {"ctrl": True}),
    ("Window", "screen.workspace_cycle_prev", "PAGE_UP", {"ctrl": True}),
    # Text editor. These work while typing in the text.
    ("Text Editor", "text.run_script", "P", {"alt": True}),
    ("Text Editor", "text.save", "S", {"alt": True}),
    ("Text Editor", "text.new", "N", {"alt": True}),
    # Viewport: editing the active vector layer.
    # A raster layer's select, paint and move tools.
    ("Raster", "raster.select_all", "A", {}),
    ("Raster", "raster.select_none", "A", {"alt": True}),
    ("Raster", "raster.select_invert", "I", {"ctrl": True}),
    ("Raster", "raster.clear", "X", {}),
    ("Raster", "raster.clear", "DEL", {}),
    ("Raster", "raster.copy_to_layer", "J", {"ctrl": True}),
    # Transform Pixels' box, while it is up (their polls), before the select tools' own keys.
    ("Raster", "raster.transform_apply", "RET", {}),
    ("Raster Sculpt", "raster.sculpt_finish", "RET", {}),
    ("Raster", "raster.transform_cancel", "ESC", {}),
    ("Raster", "raster.transform_warp_toggle", "W", {}),
    ("Raster", "raster.transform_nudge_left", "LEFT_ARROW", {}),
    ("Raster", "raster.transform_nudge_right", "RIGHT_ARROW", {}),
    ("Raster", "raster.transform_nudge_up", "UP_ARROW", {}),
    ("Raster", "raster.transform_nudge_down", "DOWN_ARROW", {}),
    ("Raster", "raster.transform_nudge_left_far", "LEFT_ARROW", {"shift": True}),
    ("Raster", "raster.transform_nudge_right_far", "RIGHT_ARROW", {"shift": True}),
    ("Raster", "raster.transform_nudge_up_far", "UP_ARROW", {"shift": True}),
    ("Raster", "raster.transform_nudge_down_far", "DOWN_ARROW", {"shift": True}),
    ("Raster", "raster.transform_start", "T", {"ctrl": True}),
    ("Raster", "raster.select_tool_next", "W", {}),
    ("Raster", "raster.tool_brush", "B", {}),
    ("Viewport", "view.overlays_toggle", "Z", {"alt": True}),
    ("Viewport", "view.snap_toggle", "TAB", {"shift": True}),
    ("Viewport", "view.wireframe_toggle", "Z", {"shift": True}),
    ("Viewport", "view.shading_pie", "Z", {}),
    ("Viewport", "mesh.make_segment", "F", {}),
    # Local View: the picked layers alone, and back.
    ("Viewport", "view.local_view", "SLASH", {}),
    ("Viewport", "view.local_view", "NUMPAD_SLASH", {}),
    ("Window", "wm.edit_pose_toggle", "ACCENT_GRAVE", {}),
    # Camera View, each viewport's own (0 or Numpad 0), Align Camera to View, Frame Camera and Frame All.
    ("Viewport", "view.camera_view", "0", {}),
    ("Viewport", "view.camera_view", "NUMPAD_0", {}),
    ("Viewport", "view.camera_to_view", "0", {"ctrl": True, "alt": True}),
    ("Viewport", "view.camera_to_view", "NUMPAD_0", {"ctrl": True, "alt": True}),
    ("Viewport", "view.frame_camera", "HOME", {}),
    ("Viewport", "view.frame_all", "HOME", {"shift": True}),
    ("Viewport", "screen.redo_last", "F9", {}),
    ("Viewport", "transform.translate", "G", {}),
    # Draw order: Ctrl ] / Ctrl [ one step, with Shift all the way.
    # [ and ]: the previous or next child of the switch holding the active layer, keyed.
    # A Frame by Frame layer's first: the drawing before or after shown there; with Shift, to where a drawing starts.
    ("Window", "fbf.drawing_previous", "LEFT_BRACKET", {}),
    ("Window", "fbf.drawing_next", "RIGHT_BRACKET", {}),
    ("Window", "fbf.block_previous", "LEFT_BRACKET", {"shift": True}),
    ("Window", "fbf.block_next", "RIGHT_BRACKET", {"shift": True}),
    ("Window", "layer.switch_previous", "LEFT_BRACKET", {}),
    ("Window", "layer.switch_next", "RIGHT_BRACKET", {}),
    ("Window", "layer.draw_order_forward", "RIGHT_BRACKET", {"ctrl": True}),
    ("Window", "layer.draw_order_backward", "LEFT_BRACKET", {"ctrl": True}),
    ("Window", "layer.draw_order_front", "RIGHT_BRACKET", {"ctrl": True, "shift": True}),
    ("Window", "layer.draw_order_back", "LEFT_BRACKET", {"ctrl": True, "shift": True}),
    # Clip to Below: show the layer only inside the one below.
    ("Window", "mask.clip_to_below", "G", {"ctrl": True, "alt": True}),
    ("Viewport", "transform.rotate", "R", {}),
    ("Viewport", "transform.resize", "S", {}),
    # Snap pie: the 2D cursor and the selection to each other, the grid and the active one.
    ("Viewport", "view.snap_pie", "S", {"shift": True}),
    # The tools round the mouse: a click in its middle goes back to the last one used.
    ("Viewport", "view.tool_pie", "TAB", {"ctrl": True}),
    ("Viewport", "transform.proportional_toggle", "O", {}),
    ("Viewport", "transform.proportional_falloff_cycle", "O", {"shift": True}),
    ("Viewport", "transform.proportional_connected_toggle", "O", {"alt": True}),
    # Bones first: each works only on a bone layer, so on a drawing the mesh operator takes the key.
    ("Viewport", "armature.extrude", "E", {}),
    ("Viewport", "armature.duplicate_move", "D", {"shift": True}),
    # The bone layer's Add menu: a Bone, 2 Axis Controller or Pin at the 2D cursor.
    ("Viewport", "armature.add_menu", "A", {"shift": True}),
    # Add menu on a drawing: a point, line, square, circle or grid at the 2D cursor.
    ("Viewport", "mesh.add_menu", "A", {"shift": True}),
    ("Viewport", "armature.parent_set_menu", "P", {"ctrl": True}),
    ("Viewport", "armature.apply_menu", "A", {"ctrl": True}),
    ("Viewport", "armature.parent_clear_menu", "P", {"alt": True}),
    ("Viewport", "armature.move_to_collection_menu", "M", {}),
    ("Viewport", "armature.assign_to_collection_menu", "M", {"shift": True}),
    # An active Media layer: the layer itself (Clear Location / Rotation / Scale).
    ("Viewport", "layer.clear_location", "G", {"alt": True}),
    ("Viewport", "layer.clear_rotation", "R", {"alt": True}),
    ("Viewport", "layer.clear_scale", "S", {"alt": True}),
    ("Viewport", "armature.clear_location", "G", {"alt": True}),
    # Selected points, when no bone is picked (the first operator that can run takes the key).
    ("Viewport", "mesh.clear_location", "G", {"alt": True}),
    ("Viewport", "armature.clear_rotation", "R", {"alt": True}),
    ("Viewport", "mesh.clear_handles", "R", {"alt": True}),
    ("Viewport", "armature.clear_scale", "S", {"alt": True}),
    # Points: Shrink/Fatten (the line's width at them).
    ("Viewport", "transform.radius", "S", {"alt": True}),
    ("Viewport", "mesh.extrude", "E", {}),
    ("Viewport", "mesh.duplicate_move", "D", {"shift": True}),
    # Separate > Selection: the selected pieces into a layer of their own.
    ("Viewport", "mesh.move_to_layer_menu", "P", {}),
    ("Viewport", "anim.keyframe_insert", "I", {}),
    # A guide tool's picked guide goes first.
    ("Viewport", "guide.delete_picked", "X", {}),
    ("Viewport", "guide.delete_picked", "DEL", {}),
    ("Viewport", "armature.bone_delete", "X", {}),
    ("Viewport", "armature.select_all", "A", {}),
    ("Viewport", "armature.select_none", "A", {"alt": True}),
    ("Viewport", "armature.select_invert", "I", {"ctrl": True}),
    ("Viewport", "armature.bone_delete", "DEL", {}),
    ("Viewport", "anim.keyframe_delete", "I", {"alt": True}),
    # Add IK (Shift I) and Clear IK (Ctrl Alt I) on the active bone; U pins or unpins its IK End.
    ("Viewport", "armature.ik_end_add", "I", {"shift": True}),
    ("Viewport", "armature.ik_remove", "I", {"ctrl": True, "alt": True}),
    ("Viewport", "armature.ik_pin_toggle", "U", {}),
    # Shape stacking order: one step, or all the way with Shift.
    ("Viewport", "mesh.shape_raise", "PAGE_UP", {}),
    ("Viewport", "mesh.shape_lower", "PAGE_DOWN", {}),
    ("Viewport", "mesh.shape_raise_to_front", "PAGE_UP", {"shift": True}),
    ("Viewport", "mesh.shape_lower_to_back", "PAGE_DOWN", {"shift": True}),
    # Off the setup frame Ctrl C and Ctrl V copy and paste the selected bones' and points' pose.
    ("Viewport", "pose.copy", "C", {"ctrl": True}),
    ("Viewport", "pose.paste", "V", {"ctrl": True}),
    ("Viewport", "pose.paste_flipped", "V", {"ctrl": True, "shift": True}),
    ("Viewport", "armature.copy", "C", {"ctrl": True}),
    ("Viewport", "armature.paste", "V", {"ctrl": True}),
    ("Viewport", "mesh.copy", "C", {"ctrl": True}),
    ("Viewport", "mesh.paste", "V", {"ctrl": True}),
    ("Viewport", "view.select_box", "B", {}),
    ("Viewport", "mesh.select_all", "A", {}),
    ("Viewport", "mesh.select_none", "A", {"alt": True}),
    ("Viewport", "mesh.select_invert", "I", {"ctrl": True}),
    ("Viewport", "mesh.select_linked_pick", "L", {}),
    # Link/Transfer Data: the active one's settings onto the others picked.
    ("Viewport", "wm.link_data_menu", "L", {"ctrl": True}),
    ("Viewport", "mesh.deselect_linked_pick", "L", {"shift": True}),
    ("Viewport", "mesh.select_mode_point", "1", {}),
    ("Viewport", "mesh.select_mode_edge", "2", {}),
    ("Viewport", "mesh.select_mode_shape", "3", {}),
    ("Viewport", "mesh.select_mode_shape_group", "4", {}),
    ("Viewport", "mesh.delete_menu", "X", {}),
    # Merge menu (M), for points; on a bone layer, Move to Bone Collection takes it first.
    ("Viewport", "mesh.merge_menu", "M", {}),
    ("Viewport", "mesh.delete", "DEL", {}),
    ("Viewport", "mesh.knife", "K", {}),
    # Back to the Select Box tool from any other.
    ("Viewport", "wm.tool_select", "T", {}),
    # Timeline: keys.
    ("Timeline", "anim.keys_transform_move", "G", {}),
    ("Timeline", "anim.previewrange_set", "P", {"ctrl": True, "alt": True}),
    ("Timeline", "anim.previewrange_clear", "P", {"alt": True}),
    ("Timeline", "anim.keys_transform_scale", "S", {}),
    ("Timeline", "anim.timeline_scale_spacing_modal", "S", {"alt": True}),
    # + and -: a frame more or fewer in the stretch under the playhead.
    ("Timeline", "anim.span_frame_insert", "EQUAL", {}),
    ("Timeline", "anim.span_frame_insert", "NUMPAD_PLUS", {}),
    ("Timeline", "anim.span_frame_remove", "MINUS", {}),
    ("Timeline", "anim.span_frame_remove", "NUMPAD_MINUS", {}),
    ("Timeline", "anim.keys_duplicate_move", "D", {"shift": True}),
    # Clips picked in a Media layer's row go first; otherwise the selected keys.
    ("Timeline", "media.clips_delete_selected", "X", {}),
    ("Timeline", "media.clips_delete_selected", "DEL", {}),
    ("Timeline", "anim.keys_delete", "X", {}),
    ("Timeline", "anim.keys_delete", "DEL", {}),
    ("Timeline", "anim.keys_select_box", "B", {}),
    ("Timeline", "anim.keys_select_all", "A", {}),
    ("Timeline", "anim.keys_copy", "C", {"ctrl": True}),
    ("Timeline", "anim.keys_paste", "V", {"ctrl": True}),
    ("Timeline", "anim.keys_deselect_all", "A", {"alt": True}),
    ("Timeline", "anim.interpolation_menu", "T", {}),
    # Properties: a masking area under the mouse.
    ("Properties", "mask.area_delete_hovered", "X", {}),
    ("Properties", "mask.area_delete_hovered", "DEL", {}),
    ("Properties", "mask.area_duplicate_hovered", "D", {"shift": True}),
    ("Properties", "mask.areas_group", "G", {"ctrl": True}),
    # Layers editor.
    ("Layers", "layer.delete", "X", {}),
    ("Layers", "layer.select_none", "A", {"alt": True}),
    # Show Active: scroll the list to the active layer.
    ("Layers", "layer.show_active", "PERIOD", {}),
    ("Layers", "layer.show_active", "NUMPAD_PERIOD", {}),
    ("Layers", "layer.delete", "DEL", {}),
    ("Layers", "layer.copy", "C", {"ctrl": True}),
    ("Layers", "layer.paste", "V", {"ctrl": True}),
    ("Layers", "layer.duplicate", "D", {"shift": True}),
    # Duplicate Linked: a live copy.
    ("Layers", "layer.make_reference", "D", {"alt": True}),
    # Group With Selection: the picked layers into a new group (a folder).
    ("Layers", "layer.group", "G", {"ctrl": True}),
    ("Layers", "armature.move_to_collection_menu", "M", {}),
    ("Layers", "armature.assign_to_collection_menu", "M", {"shift": True}),
    # The Sculpt tool, over the viewport: its brushes, and sizing the brush (F and Shift F).
    ("Sculpt", "sculpt.brush_grab", "G", {}),
    ("Sculpt", "sculpt.brush_push", "P", {}),
    ("Sculpt", "sculpt.brush_smooth", "S", {}),
    ("Sculpt", "sculpt.brush_thickness", "T", {}),
    ("Sculpt", "sculpt.brush_pinch", "I", {}),
    ("Sculpt", "sculpt.brush_twist", "W", {}),
    ("Sculpt", "sculpt.radius_adjust", "F", {}),
    ("Sculpt", "sculpt.strength_adjust", "F", {"shift": True}),
    ("Sculpt", "sculpt.resolution_adjust", "R", {}),
    # The Path Timing graph (the timeline's sidebar), under the mouse: X deletes its picked point, F sizes its brush.
    ("Path Timing Graph", "anim.timing_point_delete", "X", {}),
    ("Path Timing Graph", "anim.timing_point_delete", "DEL", {}),
    ("Path Timing Graph", "anim.timing_radius_adjust", "F", {}),
    ("Path Timing Graph", "anim.timing_grab", "G", {}),
    ("Path Timing Graph", "anim.timing_rotate", "R", {}),
    ("Path Timing Graph", "anim.timing_scale", "S", {}),
    ("Path Timing Graph", "anim.timing_handles_menu", "V", {}),
    ("Path Timing Graph", "anim.timing_select_all", "A", {}),
    ("Path Timing Graph", "anim.timing_deselect_all", "A", {"alt": True}),
    ("Motion Path", "anim.motion_path_radius_adjust", "F", {}),
    ("Motion Path", "anim.motion_path_strength_adjust", "F", {"shift": True}),
    # The Edit brush: G R S on the selected keys, Alt S the timing around the selection, V handle types, X delete.
    ("Motion Path", "anim.motion_path_keys_grab", "G", {}),
    # Edit Timing's G: the dots picked slid along their paths.
    ("Motion Path", "anim.motion_path_dots_grab", "G", {}),
    ("Motion Path", "anim.motion_path_keys_rotate", "R", {}),
    ("Motion Path", "anim.motion_path_keys_scale", "S", {}),
    ("Motion Path", "anim.motion_path_scale_spacing_modal", "S", {"alt": True}),
    ("Motion Path", "anim.motion_path_handles_menu", "V", {}),
    ("Motion Path", "anim.motion_path_select_linked_pick", "L", {}),
    ("Motion Path", "anim.motion_path_deselect_linked_pick", "L", {"shift": True}),
    ("Motion Path", "anim.motion_path_deselect_all", "A", {"alt": True}),
    # Over a path (their poll needs one; off a path the viewport's own Ctrl C and Ctrl V).
    ("Motion Path", "anim.motion_path_copy", "C", {"ctrl": True}),
    ("Motion Path", "anim.motion_path_paste", "V", {"ctrl": True}),
    ("Motion Path", "anim.motion_path_handles_reset", "X", {}),
    ("Motion Path", "anim.motion_path_handles_reset", "DEL", {}),
    ("Motion Path", "anim.motion_path_keys_delete", "X", {}),
    ("Motion Path", "anim.motion_path_keys_delete", "DEL", {}),
    ("Motion Path", "anim.motion_path_straighten", "X", {"alt": True}),
    # One path shown at a time: [ and ] step through the others traced (with one, the switch layers' [ ]).
    ("Motion Path", "anim.motion_path_active_previous", "LEFT_BRACKET", {}),
    ("Motion Path", "anim.motion_path_active_next", "RIGHT_BRACKET", {}),
    # [ and ]: the active tool's brush a step smaller or larger (Draw, Sculpt, Weight Paint, Annotate).
    # A tool without a brush leaves them to the switch layers' [ ] (Window); the Motion Path tool keeps its own.
    ("Viewport", "brush.size_decrease", "LEFT_BRACKET", {}),
    ("Viewport", "brush.size_increase", "RIGHT_BRACKET", {}),
    ("Draw", "draw.width_adjust", "F", {}),
    ("Draw", "draw.opacity_adjust", "F", {"shift": True}),
    ("Draw", "draw.presets_popup", "SPACE", {"shift": True}),
)


def register():
    for keymap, idname, key, modifiers in KEYMAP:
        oanim.keymap.add(keymap, idname, key, **modifiers)
