"""The words of the Python docs' reference pages that the app doesn't hold: what each layer, document and module member
is, in the order the pages show them. Names, signatures, types, ranges and choices come from the app itself.

A property is (name, type, text), or just its name when the app describes it. A method is a dict: its name, its text
and its arguments' texts. tests/test_python_docs.py holds that every public member is here or in a LEFT_OUT set."""


def method(name, text, returns="", /, **args):
    return {"name": name, "text": text, "returns": returns, "args": args}


POINT = "`(x, y)`"
COLOR = "`(r, g, b, a)`, each from 0 to 1"

# --- A layer ----------------------------------------------------------------------------------------------------

LAYER = [
    ("The layer", "", [
        "name", "type",
        ("id", "int", "The layer's number, kept for good. Options called `layer` take it as text: `str(layer.id)`. Read only."),
        "visible", "render_visible", "locked", "selectable",
        ("selected", "bool", "Picked in the Layers editor. Operators work on the picked layers and the active one."),
        ("parent", "Layer", "The group it is in, or `None`. Read only."),
        ("children", "list", "The layers inside it, top first. Read only."),
        ("frame0_posed", "bool", "Whether it has a pose on frame 0, apart from its setup. Read only."),
        "opacity", "blend_mode",
        ("collections", "list", "The names of the collections it is in. Change them with `oanim.ops.layer.collection_link`. Read only."),
        "color_set", "custom_colors", "expanded", "edit_descendants",
    ]),
    ("Place", "Keys on place, turn and size go by the channels `position`, `rotation`, `scale` and `shear`.", [
        "location_x", "location_y", "rotation", "scale_x", "scale_y", "shear_x", "shear_y",
        method("to_document", "Where a point of the layer shows in the document, with its bones and groups counted in.",
               POINT, point=POINT + " in the layer"),
    ]),
    ("Keys", "A channel goes by its path, such as `position`, `rotation`, `opacity`, `points[3].pos`, `shapes[0].fill_color` or "
             "`points[3].radius`. Frame 0 is the setup pose, and keys hold the change from it.", [
        method("keyframe_insert", "Set a key at the current value, as the I key does.",
               path="The channel to key. Without one, every channel of the layer",
               frame="The frame. Without one, the current frame"),
        method("keyframes", "The keys of one channel. Each is a dict with `frame`, `value`, `interp` and the key's other settings.",
               "list", path="The channel"),
        method("keyframe_set", "Change one key.", path="The channel", frame="The key's frame",
               settings="What to change, by name: `interp` (`LINEAR`, `SMOOTH`, `EASE_IN_OUT`, `EASE_IN`, `EASE_OUT`, "
                        "`STEP`, `BEZIER`, `BACK`, `BOUNCE`, `ELASTIC`, `NOISY`, `CYCLE`), `ease`, `hold`, `interval`, "
                        "`overshoot`, `type` (`KEYFRAME` or `BREAKDOWN`) and, on position keys, `use_handles`"),
        method("keyframe_delete", "Delete the key on a frame.", "bool", path="The channel", frame="The key's frame"),
        ("key_frames", "list", "Every frame where the layer or its drawing has a key. Read only."),
        method("keyed_at", "The channels keyed on a frame.", "list", frame="The frame"),
        "key_whole_drawing",
        "mirror_x",
        method("pin_channel", "Pin a channel to the timeline, so it shows even with no keys.", path="The channel",
               pinned="Off to unpin it"),
        method("channel_pinned", "Whether a channel is pinned to the timeline.", "bool", path="The channel"),
        method("field_state", "How a field shows now: `NONE`, `ANIMATED` or `KEYED`, then whether an action bone moves it.",
               "tuple", path="The channel"),
    ]),
    ("Points and curves", "On vector layers. Points go by their place in `points`, curves by their number. Places are in "
                          "the layer's own space unless it says otherwise.", [
        ("points", "list", "Every point, as `(x, y, selected)`. Read only: move one with `set_point`."),
        ("point_count", "int", "How many points the drawing has. Read only."),
        ("curve_count", "int", "How many curves it has. Read only."),
        ("shape_count", "int", "How many shapes it has. Read only."),
        ("point_ids", "list", "Each point's id, which it keeps when other points come and go. Read only."),
        ("radii", "list", "Each point's width, from 0 to 1 of its shape's line width. Read only."),
        ("opacities", "list", "Each point's opacity, from 0 to 1. Read only."),
        ("active_point", "int", "The last point clicked, or -1."),
        method("add_curve", "Add a curve through some points, with a line along it.",
               points="A list of " + POINT, closed="Join its ends", fill="Fill it too, when it is closed"),
        method("add_primitive", "Add a box, circle or grid, as the Shape tool draws them. Its points become the selection.",
               "bool", kind="`BOX`, `CIRCLE` or `GRID`", points="Two corners, as a list of two " + POINT,
               fill="Fill it as well as outlining it", columns="A grid's columns", rows="A grid's rows"),
        method("set_point", "Move a point, as dragging it does.", index="The point", pos=POINT),
        method("place_point", "Move a point so it shows at a place in the document, whatever its bones do.",
               index="The point", pos=POINT + " in the document"),
        method("select_points", "Select points, or deselect them.", indices="A list of points",
               select="Off to deselect them"),
        method("move_points", "Move the selected points. False when none are.", "bool", offset="`(dx, dy)`"),
        ("mean_position", "tuple", "The middle of the selected points, or `None`. Setting it moves them all."),
        ("mean_radius", "float", "The selected points' mean width, or `None`. Setting it changes them all by the same amount."),
        ("mean_opacity", "float", "The selected points' mean opacity, or `None`. Setting it changes them all by the same amount."),
        method("split_segment", "Add a point on a curve without changing its shape. Returns the new point.", "int",
               curve="The curve", segment="Which of its segments, from 0", t="How far along it, from 0 to 1"),
        method("extrude_selected", "Grow a new point from each selected end, as E does before it moves. Returns the new points.",
               "list"),
        ("wires", "list", "The points each curve runs through, in order: a list for each curve. Read only."),
        method("curve_points", "The points of one curve, in order.", "list", curve="The curve"),
        method("curve_closed", "Whether a curve's ends are joined.", "bool", curve="The curve"),
        method("curve_curvatures", "How round a curve is at each of its points. 0 is a sharp corner.", "list", curve="The curve"),
        method("curve_handles", "The handles of one curve, a point at a time: `ALIGNED` or `FREE`, the handle coming in and the one going out.",
               "list", curve="The curve"),
        method("move_handle", "Move a handle. An aligned point's other handle turns with it.", curve="The curve",
               index="The point's place in the curve, from 0", side="`IN` or `OUT`", pos=POINT),
        method("place_handle", "Move a handle so it shows at a place in the document.", curve="The curve",
               index="The point's place in the curve, from 0", side="`IN` or `OUT`", pos=POINT + " in the document",
               keep_other="Leave the point's other handle where it is"),
        method("select_handle", "Pick a handle.", curve="The curve", index="The point's place in the curve, from 0",
               side="`IN` or `OUT`"),
        ("selected_edges", "list", "The edges picked, as `(curve, segment)`. Read only."),
        ("hidden_edges", "list", "The edges whose line is hidden, as `(curve, segment)`. Read only."),
        method("set_selected_edges_visible", "Show or hide the line along the selected edges. Returns how many changed.",
               "int", visible="Show them or hide them"),
        ("point_groups", "list", "The point groups, as `(name, {point: weight}, locked)`. Change them with the `oanim.ops.mesh.point_group_` operators. Read only."),
        ("active_point_group", "int", "The active point group's place in the list. Read only."),
        ("grids", "list", "The grids made with the Shape tool, as `(name, columns, rows, points)`. Read only."),
        method("shown", "Where the points and handles show in the document, with bones and groups counted in: the "
                        "points, then each curve's points with their handles.", "tuple"),
    ]),
    ("Shapes", "A shape is a fill, a line or both along some of the layer's curves. Shapes go by their place in `shapes`.", [
        ("shapes", "list", "Every shape as `(name, curves)`, the bottom one first. Read only."),
        ("shape_ids", "list", "Each shape's id, which it keeps when others come and go. Read only."),
        ("active_shape", "int", "The shape the panels show, or -1. Read only: set it with `set_active_shape`."),
        method("set_active_shape", "Make a shape the active one, as clicking it does.", index="The shape"),
        method("shape_style", "A shape's look: a dict with `fill`, `line`, `line_width`, `line_align`, `has_fill`, "
                              "`has_outline`, `hidden`, `fill_rule`, `brush`, `material` and `use_parent_line`.",
               "dict", index="The shape"),
        method("set_shape_style", "Change a shape's look. A shape with a material changes the material.", index="The shape",
               values="What to change, by name: `fill` and `line` (" + COLOR + "), `line_width`, `line_align` "
                      "(`MIDDLE`, `INSIDE` or `OUTSIDE`), `has_fill`, `has_outline`, `fill_rule` (`LOOPS`, `EVEN_ODD` or "
                      "`NONZERO`) and `use_parent_line`"),
        method("shape_material", "The name of a shape's material, or \"\" when its look is its own.", "str", index="The shape"),
        method("shape_brush", "A shape's brush settings, as a dict. Its `name` is \"\" for a plain line.", "dict", index="The shape"),
        method("shape_position", "The middle of a shape's points.", POINT, index="The shape"),
        method("set_shape_position", "Move a shape so the middle of its points is at a place.", index="The shape", value=POINT),
        method("shape_contains", "Whether a shape's fill covers a point.", "bool", index="The shape", point=POINT),
        method("shape_outline", "A shape's outline as drawn: its points, and whether it is closed.", "tuple",
               index="The shape", steps="Points to take along each segment"),
        method("shape_widths", "A shape's outline with the line's width along it, as `(x, y, width)`.", "list",
               index="The shape", steps="Points to take along each segment"),
        "line_art",
    ]),
    ("Modifiers", "Add, move and apply them with the `oanim.ops.object.modifier_` operators.", [
        ("modifiers", "list", "The layer's modifiers, top first: dicts with `type` and the modifier's settings. Types are "
                              "`ARMATURE`, `BEVEL`, `BOOLEAN`, `RESAMPLE`, `CURVE_DEFORM`, `CAGE_DEFORM`, `MESH_DEFORM` and "
                              "`FOLLOW_DEFORM`. Read only."),
        method("modifier_set", "Change a modifier's settings.", index="The modifier's place in the stack, from 0",
               values="What to change, by the names `modifiers` gives"),
        "ignore_group_deforms",
        method("evaluated", "The drawing as it shows after its modifiers: its points, how many curves it has, and its shapes.",
               "tuple", render="As renders have it, rather than the viewport"),
        method("evaluated_outline", "A shape's outline after the modifiers: its points, and whether it is closed.", "tuple",
               shape="The shape", steps="Points to take along each segment", render="As renders have it, rather than the viewport"),
    ]),
    ("Masks and order", "Change masks with the `oanim.ops.mask` operators.", [
        ("masks", "list", "The layer's mask cards: dicts with `name`, `kind` (`SHAPE` or `ALPHA`), `start`, `enabled`, "
                          "`render` and `steps`, the layers each step adds or takes away. Read only."),
        ("mask_summary", "str", "The masks in words, as the Masking tab says them. Read only."),
        ("masking", "list", "The names of the layers this one masks. Read only."),
        "clip_to_below", "clip_show", "clip_exclude_strokes",
        ("draw_order", "tuple", "Where it is drawn now: `NORMAL`, `FRONT` or `BEHIND`, then the other layer's name. Set it "
                                "with `oanim.ops.layer.draw_order_set`. Read only."),
    ]),
    ("Bones", "On bone layers. Bones go by name.", [
        ("bones", "list", "Every bone, as a dict. The most used: `name`, `parent`, `type` (`REGULAR`, `PIN` or "
                          "`CONTROLLER_2D`), `position`, `angle` (radians), `scale`, `length`, `strength`, `head`, `tail`, "
                          "`setup_position`, `setup_angle`, `selected` and `active`. Read only: change one with `bone_set`."),
        ("bones_keyed", "list", "As `bones`, but where the keys put them, without bone dynamics. Read only."),
        method("bone_set", "Pose a bone or change it.", name="The bone",
               values="What to change, by name: `position`, `angle` (radians), `scale`, `length`, `strength`, `name`, "
                      "`bendy`, `shape`, `color_set` and, on a controller, `knob`"),
        method("bone_pose", "A bone's two ends as posed now: `(head_x, head_y, tail_x, tail_y)`.", "tuple", name="The bone"),
        method("select_bone", "Select a bone and make it the active one.", name="The bone, or \"\" for none",
               extend="Keep what is selected already", part="`BONE`, or `HEAD` or `TAIL` for one end"),
        method("box_select_bones", "Select the bones in a box.", corner_a=POINT, corner_b=POINT,
               whole="Take any bone the box touches, not only ends inside it", extend="Keep what is selected already",
               deselect="Deselect them instead"),
        ("selected_bone_bounds", "tuple", "The box around the selected bones, as two corners, or `None`. Read only."),
        method("rotate_bones", "Turn the selected bones, each about its base.", angle="In radians"),
        method("scale_bones", "Scale the selected bones.", factor="How much", axis="`X`, `Y` or \"\" for both",
               squash="Keep their area: longer and thinner, or shorter and fatter"),
        method("move_bone_ends", "Move the selected bones or ends. False when none are.", "bool", offset="`(dx, dy)`"),
        method("transform_bones", "Scale and turn the selected bones about a point, then move them.", "bool",
               offset="`(dx, dy)`", scale="`(x, y)`", angle="In radians", pivot=POINT + ". Without one, their middle"),
        method("bone_constraints", "A bone's constraints, top first: dicts with `type` and the constraint's settings.", "list",
               bone="The bone"),
        method("bone_constraint_set", "Change a constraint's settings. Add one with `oanim.ops.armature.constraint_add`.",
               bone="The bone", index="The constraint's place in the stack, from 0",
               values="What to change, by the names `bone_constraints` gives"),
        ("actions", "list", "The bone layer's actions: dicts with `name`, `kind` (`ACTION`, `ACTION_BONE` or `FIX`), `frame`, "
                            "`mute`, `loop` and `length`. Change them with the `oanim.ops.anim.action_` operators. Read only."),
        ("action_bone_actions_playing", "list", "The action bone actions playing now, as `(name, frame, share)`. Read only."),
        ("bone_fixes", "list", "The fix actions, which follow bones: dicts with `name`, `follows`, `end`, `frame`, `strength`, "
                               "`fade` and `blend`. Read only."),
        ("bone_collections", "list", "The Collections panel: dicts with `name`, `visible`, `solo`, `bones` and `layers`. Read only."),
        ("bone_family", "list", "The names of the bone layers worked on together with this one. Read only."),
        "sub_bone_group",
    ]),
    ("Following bones", "On layers inside a bone layer.", [
        ("parent_bone", "str", "The bone the whole layer follows, or \"\". Set it with `oanim.ops.layer.parent_bone_set`. Read only."),
        ("parent_bone_deform", "str", "What its Parent Bone moves: `LAYER` (the layer as a whole) or `CURVE` (its points). Read only."),
        ("parent_bone_head", "float", "How much of the bone, from its head, keeps the drawing's size as the bone stretches, 0 to 1. Read only."),
        ("parent_bone_tail", "float", "As `parent_bone_head`, from the bone's tail. Read only."),
        ("parent_bone_attached_to", "str", "What it follows of the bone: `BODY`, `HEAD` or `TAIL`. Read only."),
        ("parent_bone_turn", "str", "How it turns at a head or tail: `BONE`, `HALF` or `NONE`. Read only."),
        ("parent_bone_group", "str", "The group whose Parent Bone wins over this layer's own, or \"\". Read only."),
        ("weights", "list", "Each point's weights, as `{bone: weight}`. Change them with the `oanim.ops.weight` operators. Read only."),
        method("bone_weights", "How strongly a bone moves each point, from 0 to 1.", "list", bone="The bone"),
        ("point_bones", "list", "The bone that moves each point most, \"\" where none does. Read only."),
        method("weight_paint", "One dab of the Weight Paint brush. Returns how many points changed.", "int",
               center=POINT, radius="How far it reaches", bone="The bone", weight="The weight to paint, from 0 to 1",
               strength="How much of it this dab lays down", mode="`DRAW`, `ADD` or `SUBTRACT`",
               normalize="Keep each point's weights adding up to 1", selected_only="Paint selected points only",
               keep_animation="Keep the drawing where it shows on every keyed frame"),
        "edit_with_bones",
        ("edited_with_bones", "bool", "Whether its points are edited along with the bones now. Read only."),
        ("action_owners", "list", "The bone layers whose actions reach this layer, the nearest first. Read only."),
    ]),
    ("Switches", "On switch layers. Set what one shows with `oanim.ops.layer.switch_set`.", [
        ("switch_active", "str", "The child it shows now, or `None`. Read only."),
        ("switch_default", "str", "The child it shows on frame 0 and wherever no key picks one. Read only."),
        ("switch_linked", "list", "The switches linked with it by name. Read only."),
        ("switch_link_names", "list", "The drawing names a linked switch's keys can pick. Read only."),
        ("switch_missing", "str", "The name its keys pick that it has no drawing for, or \"\". Read only."),
        ("switch_aliases", "list", "The other names this drawing answers to in a linked switch. Read only."),
        "link_same_named",
    ]),
    ("References", "On references, the live copies of another layer.", [
        ("reference_source", "Layer", "The layer it shows, or `None`. Read only."),
        ("reference", "dict", "Its settings: `edit_points`, `follow_animation` and `match_original`. Change them with "
                              "`oanim.ops.layer.reference_set`. Read only."),
        method("reference_overrides", "What it changes of its original: a dict with `points`, `handles`, `looks`, `swaps`, "
                                      "`weights` and `channels`.", "dict"),
    ]),
    ("Frame by Frame layers", "Add one with `oanim.ops.layer.new_fbf_vector`, `new_fbf_raster` or `new_fbf_group`.", [
        ("frame_by_frame", "bool", "Whether it is a Frame by Frame layer or group. Read only."),
        ("drawings", "list", "Its drawings, as dicts with `id`, `name` and `mark`. Read only."),
        ("exposures", "list", "Which drawing is shown when, as dicts with `start`, `length` (`None`: on to the end) and "
                              "`drawing`, its id. Read only."),
        ("drawing_shown", "int", "The id of the drawing shown now, or `None`. Read only."),
        ("drawing_step", "int", "How many frames a new drawing is held. Set it with `oanim.ops.fbf.step_set`. Read only."),
        method("drawing_new", "Adds a drawing after the one shown and goes to it to draw. Its id, or `None`.", "int",
               mode="`BLANK`, `DUPLICATE` (a copy of the one shown) or `EMPTY` (blank, held as long as the one shown).",
               frame="The frame. Without one, the current frame.", step="How many frames it is held. Without one, the layer's step.",
               here="Put it on the frame itself, splitting the hold there."),
        method("exposure_set", "Shows a drawing on a frame, or holds the one there. Whether anything changed.", "bool",
               frame="A frame of the block, or where nothing is shown, the new one's first.", drawing="The drawing's id or name.",
               length="How many frames it is held."),
    ]),
    ("Raster layers", "", [
        ("raster_info", "dict", "The picture's `pixel_size`, `resolution`, `camera_resolution`, `bytes`, `strokes` and "
                                "`show_tiles`. Read only."),
        method("raster_pixel", "The colour at a place, as `(r, g, b, a)` with the colour already multiplied by its alpha.",
               "tuple", x="Across, in the layer", y="Up, in the layer"),
        "raster_show_tiles",
    ]),
    ("Media layers", "", [
        ("media_clips", "list", "The clips in time order: dicts with `id`, `filepath`, `start`, `length`, `in_point`, `end`, "
                                "`timing`, `missing` and more. Change one with `oanim.ops.media.clip_set`. Read only."),
        method("media_shown", "What shows on a frame, as `(clip id, seconds into its file)`, or `None` between clips.", "tuple",
               frame="The frame. Without one, the current frame"),
        "media_guide", "media_fit", "media_greyscale", "media_tint_amount", "media_in_front", "media_dont_auto_key",
        "media_volume", "media_muted",
    ]),
    ("Text layers", "", [
        "text_body",
        ("text_runs", "list", "The text in runs of one look each: dicts with `text`, `font`, `weight`, `italic`, `size`, "
                              "`has_fill`, `has_outline`, `fill`, `line`, `line_width`, `brush` and `material`. Set it to "
                              "restyle the text."),
        ("text_bounds", "tuple", "The box around the text, as two corners. Read only."),
        "text_align", "text_line_spacing", "text_letter_spacing", "text_word_spacing", "text_shear", "text_box_width",
        "text_dont_auto_key",
    ]),
    ("Gradient layers", "Change the stops with the `oanim.ops.gradient` operators.", [
        ("is_gradient", "bool", "Whether it is a gradient layer. Read only."),
        ("gradient", "dict", "Its settings and `stops`, each stop with `color`, `midpoint` and `falloff`. Read only."),
        "gradient_type", "gradient_ends", "gradient_mix", "gradient_squash",
        method("gradient_sample", "The colour at a place in the document: a dict with `color`, `along` and `length`.", "dict",
               x="Across", y="Up"),
        method("gradient_places", "Where its stops and the ticks between them are in the document.", "dict"),
        method("gradient_image", "The gradient as a picture over the camera's frame, in bytes: red, green, blue and alpha, "
                                 "rows from the top, the colour already multiplied by its alpha.", "bytes",
               width="In pixels", height="In pixels"),
    ]),
]
LAYER_LEFT_OUT = {
    # An older name, or the same thing by another.
    "select", "painted_weights", "smart_actions_playing",
    # What the app's own tests look at, or a step of a tool.
    "deform_blend_view", "deform_falloff_view", "deform_grid_view", "deform_range_view", "deform_weights",
    "drag_bone_ends", "evaluated_handles", "evaluated_line_edges", "evaluated_line_runs", "evaluated_shape",
    "extrude_align", "gradient_handle_drag", "grid_map", "line_shows", "open_end_handles", "raster_tiles", "shape_dabs",
    "shape_placed", "shape_runs", "shape_tree", "stamp_turns",
}

# --- The document -----------------------------------------------------------------------------------------------

DOCUMENT = [
    ("The document", "", [
        "name", "width", "height", "resolution_linked", "fps", "layer_count",
        ("action", "str", "The action being edited in the timeline. \"\" is the main animation."),
    ]),
    ("Frames and playback", "Frame 0 is the setup pose. The animation starts on frame 1.", [
        "frame_current", "frame_start", "frame_end", "use_preview_range", "frame_preview_start", "frame_preview_end",
        "sync_mode", "play_audio", "use_audio_scrub",
    ]),
    ("Keying", "", ["auto_key", "auto_key_mode", "auto_freeze_keys", "time_together", "timeline_only_selected",
                    "timeline_lock"]),
    ("Rendering", "", ["render_format", "render_transparent", "render_sound", "render_quality", "render_samples"]),
    ("Camera", "`oanim.data.camera` has these too, and takes keys.", ["camera_zoom", "camera_roll", "camera_passepartout"]),
    ("Onion skins", "", ["onion_skin", "onion_style", "onion_tint", "onion_opacity", "onion_mode", "onion_before", "onion_after", "onion_step", "onion_fade",
                         "onion_all_layers"]),
    ("Motion paths", "", ["motion_paths", "path_before", "path_after", "path_all", "path_step", "path_lines",
                          "path_show_all", "path_own_motion", "path_dot_colors", "path_relative"]),
    ("Gravity and wind", "What moves bones with a Dynamics constraint.",
     ["gravity", "wind", "wind_direction", "wind_gusts", "wind_gust_speed", "wind_turbulence", "simulation_start"]),
]
DOCUMENT_LEFT_OUT = set()

# --- oanim.data --------------------------------------------------------------------------------------------------

DATA = [
    ("oanim.data", "", [
        ("document", "Document", "The open document: its frames, size and settings."),
        ("layers", "Layers", "Its layers."),
        ("texts", "Texts", "Its text blocks, the ones the Text Editor shows."),
        ("camera", "Camera", "Its camera."),
        ("filepath", "str", "The .oanim file it was opened from or saved to, or \"\". Read only."),
        ("is_dirty", "bool", "Whether it has changes that aren't saved. Read only."),
        ("materials", "list", "The shared looks shapes link to: dicts with `name`, `users`, `fill`, `line`, `line_width` and "
                              "`brush`. Change them with the `oanim.ops.material` operators. Read only."),
        ("collections", "list", "The names of its collections. Read only."),
        ("draw_order", "list", "The names of the layers as drawn now, the bottom one first. Read only."),
        ("joint_patches", "list", "Pairs of overlapping layers drawn as one shape: dicts with `id`, `layers` (two names), "
         "`front`, `length` and `side` (0 to 1), `ends` (`BRUSH`, `FLAT`), `crease` (`WHEN_BENT`, `ALWAYS`, `SHAPE`), `shape`, "
         "`enabled`, `render`, `creases` and `widths`. Change them with `oanim.ops.mask.joint_add`, `joint_set` and `joint_remove`."),
        ("drivers", "list", "The drivers, which work values out from other values: dicts with `target`, `type`, "
                            "`expression`, `vars`, `value` and more. Change them with the `oanim.ops.anim.driver_` "
                            "operators. Read only."),
        ("annotations", "list", "The notes drawn over the animation: dicts with `points`, `color`, `thickness`, `start` and "
                                "`end`. Read only."),
        ("guides", "list", "The drawing guides: dicts with `type`, `points`, `lines`, `hidden` and `locked`. Change them with "
                           "the `oanim.ops.guide` operators. Read only."),
        ("active_guide", "int", "The picked guide, or -1. Read only."),
        ("guide_settings", "dict", "How all the guides show: `show`, `hue` and `opacity`. Read only."),
        ("simulation", "Layer", "Gravity and wind as channels that take keys: `gravity`, `wind`, `wind_direction`, "
                                "`wind_gusts`, `wind_gust_speed` and `wind_turbulence`."),
    ]),
]
DATA_LEFT_OUT = set()

LAYERS = [
    ("active", "Layer", "The active layer, or `None`. Set it to make another layer active."),
    method("all", "Every layer, those inside groups too, top first.", "list"),
]
TEXTS = [
    ("active", "Text", "The text the Text Editor shows, or `None`. Set it to show another."),
    method("new", "Add a text block.", "Text", name="Its name"),
    method("remove", "Delete a text block.", text="The text"),
    method("keys", "Their names.", "list"),
]
TEXT = [
    ("name", "str", "Its name. Read only."),
    ("body", "str", "The whole text."),
    ("filepath", "str", "The file it was opened from, or \"\". Read only."),
]
CAMERA = [
    ("position", "tuple", "The middle of its frame, as `(x, y)`."),
    ("zoom", "float", "2 shows half as much. At 1 the frame is 2 units tall."),
    ("roll", "float", "Its turn in degrees, counter-clockwise."),
    ("passepartout", "float", "How dark the canvas outside its frame is in the viewport, from 0 to 1."),
    ("selected", "bool", "Picked in the Layers editor."),
    method("to_frame", "Where a point of the document is in the camera's frame, which runs from -1 to 1 up, and as much "
                       "further across as it is wider.", POINT, point=POINT + " in the document"),
]

# --- The other modules -------------------------------------------------------------------------------------------

CONTEXT = [
    ("document", "Document", "The open document, the same as `oanim.data.document`."),
    ("area_type", "str", "The editor under the mouse, such as `Viewport`, `Timeline` or `Text Editor`."),
    ("is_playing", "bool", "Whether the animation is playing."),
    ("is_background", "bool", "Whether Open Animate runs without a window."),
    ("statistics", "dict", "What the status bar counts: `mode`, `name` and, as `(selected, all)`, `points`, `curves`, "
                           "`segments`, `shapes`, `bones` and `layers`. `text` is the whole line."),
]
OPERATOR = [
    ("idname", "str", "The name Python runs it by, as `group.name`. `layer.spread` runs as `oanim.ops.layer.spread()`."),
    ("label", "str", "Its name in the app."),
    ("description", "str", "What it does, for its tooltip. Without one, the class's docstring."),
    ("undo", "bool", "Whether running it is one undo step. On unless you set it to `False`."),
    method("execute", "The work itself. Return `{'FINISHED'}`, or `{'CANCELLED'}` if nothing changed.", "set",
           context="The same as `oanim.context`"),
    method("poll", "Whether it can run now. A class method, and you can leave it out.", "bool",
           context="The same as `oanim.context`"),
]
UTILS = [
    method("register_class", "Add an operator of yours to `oanim.ops`. Registering it again replaces it.",
           cls="A class based on `oanim.types.Operator`"),
    method("unregister_class", "Take an operator of yours out again.", cls="The class"),
    method("flip_name", "The same name for the other side: `arm_L` gives `arm_R`. A name with no side comes back as it is.",
           "str", name="The name"),
]
KEYMAP = [
    method("add", "Put an operator on a key. A key already used in that keymap gets the new operator.",
           keymap="`Window` for everywhere, or an editor: `Viewport`, `Timeline`, `Layers`, `Properties` or `Text Editor`",
           idname="The operator, such as `layer.duplicate`",
           type="The key: `A`, `F5`, `SPACE`, `TAB`, `ESC`, `RET`, `DEL`, `LEFT_ARROW` and so on",
           ctrl="Hold Ctrl", shift="Hold Shift", alt="Hold Alt"),
    method("items", "Every shortcut, as `(keymap, operator, key)`.", "list"),
    method("changes", "The shortcuts changed in Preferences, as JSON.", "str"),
    method("load_changes", "Put back shortcuts that `changes` gave.", text="The JSON"),
]
ASSETS = [
    ("library", "str", "The asset library's folder, or \"\" when none is chosen. Read only."),
    method("brushes", "The brush shapes: dicts with `name` and `images`.", "list"),
    method("grains", "The names of the paper grains.", "list"),
    method("brush_presets", "The brushes: dicts with `name`, `brush` (its settings), `shape` and `group`.", "list",
           library="The asset library's, rather than this document's"),
    method("brush_categories", "The asset library's brush groups, in the brush panel's order.", "list"),
    method("brush_project_groups", "This document's brush groups, in the brush panel's order.", "list"),
    method("brush_dab_count", "How many stamps a brush lays along a straight line.", "int", name="The brush",
           length="How long the line is", width="How wide the line is"),
]
MEDIA = [
    method("probe", "What a file is: a dict with `kind` (`IMAGE`, `SEQUENCE`, `VIDEO`, `AUDIO` or `NONE`), `width`, "
                    "`height`, `duration`, `fps`, `frame_count`, `has_audio` and `error`.", "dict",
           filepath="The file's path", sequence="Read the numbered pictures beside it as one sequence"),
    method("pixel", "One pixel of a picture or video: its width and height, the colour and the frame's time. `None` when it "
                    "can't be read.", "tuple",
           filepath="The file's path", seconds="How far into it", x="From the left", y="From the top",
           sequence="Read the numbered pictures beside it as one sequence"),
    method("mix", "The document's sound, as playback hears it: left and right in turn, at 48,000 a second.", "list",
           seconds="Where to start", frames="How many samples of each side"),
    method("missing_count", "How many of the document's media files can't be found.", "int"),
]
TOP = [
    method("layers_at", "The layers drawn at a point, top first, as Select Layer finds them.", "list",
           point=POINT + " in the document"),
    method("text_fonts", "The names of the fonts a text layer can use.", "list"),
    method("text_font_installed", "Whether a font is on this computer.", "bool", family="The font's name"),
    method("text_font_from_postscript", "A font by its PostScript name, as `(family, weight, italic)`, or `None`.", "tuple",
           name="Such as `Arial-Black`"),
]

# --- Operators ---------------------------------------------------------------------------------------------------

# Each group: its title, a line about it, then headings and the operators under each (a pattern on the name after the
# dot; the first that matches wins). A group with no headings is one list.
GROUPS = {
    "anim": ("Animation", "Keys, actions, the timeline, motion paths and drivers.", [
        ("Keys", r"keyframe_|pose_clear|keys_(insert|delete|duplicate|copy|paste|offset|scale)$|keyed_go|match_timing|key_whole"),
        ("Selecting keys", r"keys_(select|deselect)|timeline_stretch_pick"),
        ("Interpolation", r"keys_interpolation|interpolation_"),
        ("The timeline", r"timeline_|span_|channel_pin|pins_|previewrange_"),
        ("Actions", r"action_"),
        ("Drivers", r"driver_"),
        ("Motion paths: which show", r"motion_path_(on_path|pin|active|style|relative|snapshot|brush_set)"),
        ("Motion paths: selecting", r"motion_path_(select|handle_select|deselect)"),
        ("Motion paths: keys and shape", r"motion_path_(move|breakdown|key_add|keys_|key_delete|key_to|control|handle|straighten|smooth_arc|copy|paste|stroke|use_handles|stretch_reset)"),
        ("Motion paths: timing", r"motion_path_|timing_"),
    ]),
    "layer": ("Layer", "Add, arrange and change layers. They work on the active layer and the picked ones, as the Layers "
                       "menu does.", [
        ("Add", r"new"),
        ("Switch layers", r"switch_|rename_here|wrap_in_switch|convert_to_switch"),
        ("References", r"reference_|make_reference|break_reference"),
        ("Arrange", r"move_|group|ungroup|wrap_"),
        ("Draw order", r"draw_order"),
        ("Mirror X", r"mirror_x_set"),
        ("Copy and change", r"duplicate|delete|copy$|paste|symmetrize|convert_|trace_|masks_copy|clear_"),
        ("Bones and collections", r"parent_bone|bone_|edit_with_bones|collection|color_set|copy_color"),
        ("Find and select", r"select_|show_active|auto_focus"),
    ]),
    "fbf": ("Frame by Frame", "The drawings of Frame by Frame layers and when they are shown.", []),
    "armature": ("Armature", "Bones: adding, posing, constraints, IK, controllers and collections.", [
        ("Add bones", r"bone_add|bone_primitive|controller_add|pin_add|extrude|subdivide|duplicate_move|symmetrize|copy$|paste"),
        ("Select", r"select_|bone_go"),
        ("Pose", r"translate|rotate|resize|cage_transform|transform|clear_|match_pose|apply_"),
        ("Parents and structure", r"parent_|bone_parent|bone_delete|bone_relations|bone_convert|move_to_group|copy_bone_color"),
        ("Constraints", r"constraint|limit_angle|dynamics"),
        ("IK", r"ik_"),
        ("Bendy bones", r"curve_|bendy"),
        ("Controllers", r"controller_"),
        ("Action bones", r"bone_(turn|drive|slide)"),
        ("Fix actions", r"bone_fix"),
        ("Swapping bones in a switch", r"bone_swap|bone_link|swaps_"),
        ("Collections", r"collection|move_to_collection|assign_to|bone_collection"),
    ]),
    "mesh": ("Mesh", "Points, curves and shapes on vector layers.", [
        ("Add", r"primitive_|paste|copy"),
        ("Select", r"select_"),
        ("Move and bend", r"translate|rotate|resize|radius|smooth_points|slide|transform_selected|cage_transform|clear_|symmetrize|points_"),
        ("Points and curves", r"delete$|delete_points|delete_edges|dissolve|subdivide|merge|make_segment|extrude|duplicate|separate$|move_to_layer|peak|smooth$|handles|decimate"),
        ("Shapes", r"shape_|delete_shape|connect_lines|trim_to_line_art|join_fills|separate_fills|brush_set|style_copy"),
        ("Point groups", r"point_group"),
    ]),
    "raster": ("Raster", "Pixels on raster layers: selecting them, moving them and warping them.", [
        ("Select", r"select_"),
        ("The picture", r"fill|clear|copy_to|move_pixels|resolution|match_camera|tool_brush"),
        ("Transform Pixels", r"transform_"),
        ("Sculpt", r"warp_|sculpt_"),
    ]),
    "wm": ("Files and tools", "Opening and saving files, and switching tools.", [
        ("Files", r"read_|open_|save_|revert|recover|quit"),
        ("Tools", r"tool_"),
        ("The app", r""),
    ]),
    "view": ("View", "What the viewport shows, and the 2D cursor.", [
        ("The 2D cursor and the grid", r"snap_(cursor|selected)"),
        ("The viewport", r""),
    ]),
    "screen": ("Playback and frames", "Playing the animation, going to frames, and switching, renaming and moving workspaces.", [
        ("Playing", r"animation_|stepped"),
        ("Going to frames", r"frame_|keyframe_"),
        ("The window", r""),
    ]),
    "mask": ("Mask", "Mask cards and Clip to Below.", [
        ("Cards", r"add|remove|set|move|duplicate|convert|copy|paste|group$|join"),
        ("Clip to Below", r"clip_|with_layer"),
        ("Picked areas", r"area"),
    ]),
    "brush": ("Brush", "Brush settings, presets and groups.", [
        ("Presets", r"preset_|group_"),
        ("Settings", r"setting_|copy_from|recent|size_"),
        ("Sharing", r"import|export"),
    ]),
    "sculpt": ("Sculpt", "The Sculpt tool on vector layers.", []),
    "draw": ("Draw", "The Draw tool: strokes, quick shapes, the Fill Bucket and pens.", []),
    "media": ("Media", "Images, video and sound on Media layers.", []),
    "gradient": ("Gradient", "The stops of a gradient layer.", []),
    "text": ("Text", "Text layers, and the text blocks of the Text Editor.", []),
    "weight": ("Weight", "How strongly bones move points.", []),
    "pose": ("Pose", "Copying poses.", []),
    "poselib": ("Pose library", "Poses saved in the file.", []),
    "material": ("Material", "Looks that shapes share.", []),
    "object": ("Modifier", "The active layer's modifiers.", []),
    "transform": ("Transform", "Mirroring and proportional editing.", []),
    "guide": ("Guide", "Drawing guides, which are never rendered.", []),
    "annotation": ("Annotation", "Notes over the drawing, which are never rendered.", []),
    "render": ("Render", "Rendering a frame or the whole animation.", []),
    "export": ("Export", "Saving frames as SVG or PDF.", []),
    "ed": ("Undo", "Undo and redo.", []),
    "preferences": ("Preferences", "A few settings of the app.", []),
}
