"""Window-manager helpers."""

import _oanim


def tool_follow_layer():
    """What the viewport's tool bar does each frame (not run in the background): after another kind of layer is made
    active, its own tool again, except that the weight tools and Motion Path stay on."""
    _oanim.tool_follow_layer()


def tool_pie():
    """Ctrl Tab's pie of tools as it is for the active layer: "slots" (eight, clockwise from the top: each its "tool" or
    None, the "label" it shows, and whether it is "usable" here and now), "last" (the tool used before this one, which a
    click in the middle, or letting go of Ctrl there, picks), "lit" (the slot lit to begin with, or -1), "open" (while it is, the slot lit now), "menu"
    (whether its list of tools is) and "centre" (screen pixels)."""
    return _oanim.tool_pie()


def tool():
    """The viewport tool: "SELECT", "SELECT_LAYER", "CURSOR", "ANNOTATE", "DRAW", "SHAPE", "KNIFE",
    "WEIGHT_SELECT", "WEIGHT_PAINT", "TRANSFORM_BONES", "TRANSFORM_POINTS", "SCULPT" or "MOTION_PATH"."""
    return _oanim.tool()


def annotate_mode():
    """The Annotate tool's variant: "DRAW", "LINE", "GUIDE_LINE" (at first), "GUIDE_PERSPECTIVE" or "GUIDE_GRID"."""
    return _oanim.annotate_mode()


def annotate_settings():
    """The Annotate tool's header: color (r, g, b, a) and thickness (screen pixels) new notes take, erase (the Draw |
    Erase switch: Annotate and Annotate Line erase whole notes while it is on) and radius (the eraser's, screen
    pixels)."""
    return dict(_oanim.annotate_settings())


def set_annotate(**values):
    """Change the Annotate tool's header settings by name (see annotate_settings)."""
    _oanim.annotate_settings_set(values)


def raster_sculpt_settings():
    """The Sculpt tool on a raster layer: brush ("PUSH", "RECONSTRUCT", "SMOOTH", "TWIRL"
    or "PINCH"), radius (screen pixels) and radius_pen, pressure (0 to 1, how far Push's middle moves for the pen's
    way: the header's Strength) and pressure_pen, rate (0 to 1), falloff (Proportional Editing's: "SMOOTH", "SPHERE",
    "ROOT", "INVERSE_SQUARE", "SHARP", "LINEAR" or "CONSTANT"), twirl_ccw and bloat (the way picked; Ctrl does the other), pin
    (Pin Edges) and mesh (Show Mesh)."""
    return dict(_oanim.raster_sculpt_settings())


def set_raster_sculpt(**values):
    """Change the raster Sculpt tool's settings by name (see raster_sculpt_settings)."""
    _oanim.raster_sculpt_settings_set(values)


def draw_order_pick_target(hit, moving):
    """The layer a viewport click on drawing `hit` picks with the Draw Order eyedropper (In Front
    Of... / Behind...) for the layers `moving`: the outermost group holding it that holds none of
    them, or `hit` itself (Ctrl-click always picks the drawing). Layers or ids; returns the name."""
    import oanim

    doc_layers = {l.id: l for l in oanim.data.layers.all()}
    as_id = lambda l: l if isinstance(l, int) else l.id
    return doc_layers[_oanim.draw_order_pick_target(as_id(hit), [as_id(m) for m in moving])].name


def event_simulate(type, *, ctrl=False, shift=False, alt=False, area="", typing=False):
    """Send a key press through the keymaps as if typed. Returns True if an operator ran.

    area picks the editor keymap to try first, e.g. "Viewport"; then the "Window" keymap.
    typing=True acts as if a text field has focus: keys it uses itself skip the "Window" keymap.
    """
    return _oanim.event_simulate(type, ctrl, shift, alt, area, typing)


def shading():
    """The project's Viewport Shading (saved with it): "layer_caching" (only the layers that changed, and those
    depending on them, drawn anew; the rest from images kept of them, and pans within a margin shown moved),
    "frame_cache" (playback's: Camera detail's view as shown at each frame kept, and shown again while everything the
    frame is drawn from is the same),
    "mode" (the viewport last used's, each has its own: "WIREFRAME": every shown drawing's wires and nothing filled,
    over the pictures (Media and raster layers); "SOLID": as sharp as the zoom shows, on the GPU, lines that mix, water
    edges and dual tips drawn as plain
    stamps, the line being drawn keeping them, and zoomed out past the camera's pixels drawn at them at "HIGH";
    "RENDERED": at the camera's pixels, never sharper, shown magnified past them, every effect painted, as it will
    render), "random_wire_colors" (Wireframe: each layer's wires in a colour of its own), "solid_line_art" (Solid: lines that stay inside the line art still kept inside it),
    "camera_quality" (how Rendered shows the camera's pixels: "FAST",
    hard squares zoomed in; "DEFAULT", each screen pixel the average of the camera pixels under it; "HIGH", smooth
    zoomed in and averaged from pixels twice as fine zoomed out), and the renderer: "gpu_geometry" (on by default: big fills drawn by the GPU, stencil-then-cover, and masks in the depth
    buffer, nesting without limit, and see-through layers faded as a whole; off: Classic, every
    fill cut into triangles on the CPU)."""
    return dict(_oanim.shading())


def set_shading(name, on=True):
    """Set a Viewport Shading option of the project by name ("layer_caching", "frame_cache", "random_wire_colors",
    "solid_line_art", "gpu_geometry"), "mode" (the viewport last used's) to "WIREFRAME", "SOLID" or "RENDERED", or "camera_quality" to "FAST", "DEFAULT" or "HIGH".
    ("camera_detail", the mode's old name, still sets it: True is "RENDERED".)"""
    _oanim.set_shading(name, str(on) if name in ("camera_quality", "mode") else bool(on))


def set_render_stats(on=True):
    """Record each render's statistics from now on (or stop): for benchmarks (tools/render_bench). Off by default;
    on, every render also waits for the GPU to time it."""
    _oanim.set_render_stats(bool(on))


def fill_covers(outline):
    """The area an outline's fill covers, by the triangles made for it: [(x, y)]. A background run draws nothing, so
    this is how a test sees what a fill does."""
    return _oanim.fill_covers([tuple(p) for p in outline])


def render_stats():
    """The renders' statistics recorded since last asked (set_render_stats), oldest first: dicts with width, height,
    final (a render to a file), cpu_ms (the render's own CPU time), prepare_ms (finding and making drawings before
    drawing), evaluate_ms (bones and modifiers), make_ms (making drawings, summed over the threads), its parts
    outline_ms, earcut_ms, fan_ms and stroke_ms, mask_make_ms (of make_ms, masks' shapes, made one at a time as
    they are drawn), drawings_made, gpu_ms (the GPU's time from first draw to last) and
    gpu ({kind of draw: ms}: batches, fill fans, fill covers, fan clears, mask shapes, mask passes, mask depth,
    composites, stamps, media, colour draws, clears, resolves), cpu (the same kinds: the CPU's time in their draw calls)
    and calls (how many)."""
    return list(_oanim.render_stats())


def mouse_simulate(x, y, button=None, down=True, ctrl=False, alt=False, shift=False, wheel=0.0, pen=None,
                   eraser=False, pen_down=False, scroll=(0.0, 0.0), pinch=0.0, double_tap=False):
    """Move the mouse to (x, y) in the window's UI units (as a remote screenshot of the whole
    window shows them), and press (down=True) or release a button: 0 left, 1 right, 2 middle; None
    only moves; `ctrl`, `alt`, `shift`: held; `wheel`: notches the wheel turns there (up positive,
    zooming the viewport in). Events queue and one is used per frame, so a click is a press then a
    release.

    `pen`: a pen tablet's samples arriving with this event, as Windows Ink hands them over (many to a
    frame): a list of (x, y[, pressure[, tilt_x, tilt_y[, seconds]]]) in the same units, tilts in degrees,
    seconds from now. A left press with them starts the pen's touch (`eraser`: with its eraser end), a
    release ends it; moves in between add to it. `pen_down`: the touch starts with this event even without a press,
    as a tablet read through its own messages (WinTab) can be heard after the press its touch made.

    A trackpad's gestures there: `scroll`: two fingers moving what is under them by (x, y) units, right and down
    positive; `pinch`: how much bigger, 0.1 a tenth; `double_tap`: two fingers tapped twice (Local View)."""
    _oanim.mouse_simulate(float(x), float(y), -1 if button is None else int(button), bool(down), bool(ctrl),
                          bool(alt), bool(shift), float(wheel), None if pen is None else [tuple(p) for p in pen],
                          bool(eraser), bool(pen_down), (float(scroll[0]), float(scroll[1])), float(pinch),
                          bool(double_tap))


def input_log(on=True):
    """Log the window's mouse and pen input (on clears what was logged): Windows' own messages (WM_MOUSEMOVE,
    WM_POINTERUPDATE, ...) with the mark Windows puts on mouse messages a pen or touch made, and the events SDL makes
    of them (SDL_MOUSE_MOTION, SDL_PEN_MOTION, ...), with what was dropped before ImGui (DROPPED_STRAY, HELD_RELEASE).
    For finding out what a tablet's driver sends. Read with input_log_take."""
    _oanim.input_log(bool(on))


def input_log_take():
    """What input_log has logged since last taken, oldest first, and clears it: dicts with time (seconds, the pen's
    clock), what, which (SDL's mouse or pen id; a pointer message's pointer id), x and y (window units for SDL's,
    client pixels for Windows'), button (SDL: 1 left, 3 right; a pointer message's type: 2 touch, 3 pen, 4 mouse),
    extra (a mouse message's GetMessageExtraInfo, 0xFF5157xx when a pen or touch made it; an SDL pen event's pen state;
    a mouse motion's buttons) and dropped."""
    return list(_oanim.input_log_take())


def pen(samples=False):
    """The pen tablet as last heard from: a dict with windows_ink (samples have come through Windows Ink),
    near, touching, eraser (its eraser end), pressure (0-1), tilt (degrees across and toward you), touch
    (which touch of the pen, counting from 1), sample_count (its samples) and began_ago (seconds since that touch
    began, by its first sample's time); with samples=True also
    samples, each (x, y, pressure, tilt_x, tilt_y, seconds since the touch began)."""
    return dict(_oanim.pen(bool(samples)))


def wintab_convert(x, y, pressure, azimuth, altitude, in_x=0, in_y=0, in_width=1, in_height=1, screen_x=0, screen_y=0,
                   screen_width=1, screen_height=1, pressure_max=1, azimuth_max=0, altitude_max=0):
    """A WinTab packet as the app reads it, given what the tablet's values are out of: (screen x, screen y, pressure,
    tilt_x, tilt_y)."""
    return tuple(_oanim.wintab_convert(int(x), int(y), int(pressure), int(azimuth), int(altitude), {
        "in_x": in_x, "in_y": in_y, "in_width": in_width, "in_height": in_height, "screen_x": screen_x,
        "screen_y": screen_y, "screen_width": screen_width, "screen_height": screen_height,
        "pressure_max": pressure_max, "azimuth_max": azimuth_max, "altitude_max": altitude_max}))


def wintab_drift(steps):
    """How far WinTab packets are moved to meet the cursor, after each of `steps` [(packet x, packet y, cursor x,
    cursor y)], the packet a batch's newest: [(dx, dy)]. Compared only while the pen is nearly still."""
    return [tuple(d) for d in _oanim.wintab_drift([tuple(float(v) for v in s) for s in steps])]


def wintab_clock(steps):
    """WinTab packets' times on the pen's clock: for each of `steps` [(the batch's newest packet's time in ms by the
    driver's clock, when it was heard in seconds)], that packet's time."""
    return list(_oanim.wintab_clock([(int(t), float(now)) for t, now in steps]))


def wintab_packets(packets):
    """WinTab packets ((screen x, y, raw pressure, buttons, seconds)) through the pen's input, as the tablet sends
    them."""
    _oanim.wintab_packets([(float(x), float(y), int(p), int(b), float(t)) for x, y, p, b, t in packets])


def pen_touch_take(touch, taken, held):
    """The pen's samples a press following touch `touch`, with `taken` of them, takes now (`held`: the press still
    down): (touch it follows now, samples taken of it, [(x, y, pressure, seconds)])."""
    return _oanim.pen_touch_take(int(touch), int(taken), bool(held))


def wintab_touching(packets):
    """Whether each of a run of WinTab packets [(raw pressure, buttons)] has its tip down, as the app reads them."""
    return list(_oanim.wintab_touching([(int(p), int(b)) for p, b in packets]))


def draw_shelf():
    """The Draw shelf's tiles, in order: dicts with name (the tool: Stroke Pen, Stroke Eraser, Fill Pen, Fill Eraser,
    Vector Trimmer, Bezier Pen), mode (as draw_settings' mode) and pen (the pen a click picks: the one in use for that
    kind, else the one it last used; the Stroke Pen's is the brush picked on the header's brush button)."""
    return _oanim.draw_shelf()


def draw_settings():
    """The Draw tool's settings: a dict with mode (FREEHAND, PEN, FILL_PEN, FILL_ERASER, STROKE_ERASER, TRIMMER or
    FILL_BUCKET, whose settings are draw.fill_bucket's, as last used),
    preset (the pen's name), fill_size (the Fill Pen and erasers' width, document units), erase (the eraser's
    LINES, FILLS or BOTH), erase_line (TOUCHED, WHOLE or TO_CROSSINGS), erase_crossings_all_layers (To Crossings stops at
    lines in every shown layer, not only the line's own drawing), erase_ends (ROUND or ERASER_EDGE: cut ends narrow and
    slide off the eraser), erase_selected (an eraser cuts every drawing picked in the Layers editor), trim (ends past a crossing go), join_fills (Join Same Colour: the Fill Pen's paint joins the fills of its colour it touches), use_pressure, fill,
    fill_color, line_color and sub_color (a new line's sub colour) to set (r, g, b, a),
    follow_guides (lines and erasers drawn by hand go along the drawing guides),
    weld (a stroke's ends join points they finish on), cursor_circle, hold_shape (Hold to Shape), line_width (document units), prediction (how far ahead of a pen's last sample the line is drawn while drawing, ms, 0 off: a preference),
    brush_recent (the line brushes drawn with lately, latest first, each {name, preset}), size_view and view_size
    (Size Unit View: the line view_size screen pixels across at any zoom), nib_angle (degrees) and nib_direction (0-1),
    opacity_pressure and min_opacity (pressure sets each point's opacity, from min_opacity, 0-1),
    wobble_filter and wobble_expression (0-100: a shaky hand's wobble taken out, 0 off, and how much larger movement
    is kept),
    stabilize_window (the Stroke Pen's and Fill Pen's stabilizer: how many of the pen's newest samples the line is the
    average of, 0-100, its brush's; the Fill Eraser's its own), stabilization (the other erasers': 0-1, the line lags the pen by its square in seconds, 0 none),
    fidelity (how closely the Bezier points follow the line, 0-1), pressure_curve (the two handles
    of pressure's Bezier from (0, 0) to (1, 1), as (x1, y1, x2, y2)), min_size (fraction of the width),
    speed_width and speed_opacity (-1 to 1: above 0 fast thins or fades, below 0 slow does), tilt_width and tilt_opacity
    (0-1), taper_start and taper_end (0-1 of 20 of the brush's widths, each at most a third of the line; with taper_time,
    0-1 of half a second of the pen's time), opacity_taper_start and opacity_taper_end (the ends fading evenly, as long
    and in the same units; none more than a third of the line), taper_same (Same Start and End: the end tapers as the
    start does), taper_start_shape and taper_end_shape (each end's shape from its point to
    the line's width, Hardness's falloffs: 1 Smooth, 2 Sphere, 3 Root, 4 Inverse Square (the first), 5 Sharp, 6 Linear,
    8 Custom), taper_start_curve and taper_end_curve (Custom's curve, from the point at x 0 to full at x 1, as
    brush.setting_set takes a falloff curve),
    follow_pen, pen_amount and pen_offset (degrees).
    Use Pressure (the toggle at the header's right, over every pen and brush): tool_pressure (off: every stroke presses
    fully), tool_pressure_curve (a pen's pressure goes through it first, before the pen's or brush's own: its Bezier's
    two handles as pressure_curve's) and mouse_pressure (NONE, FASTER_HEAVIER or FASTER_LIGHTER: a mouse's pressure
    from its speed).
    With the Stroke Pen the line's settings are its brush's Drawing settings (fidelity, size_view and view_size stay
    the tool's), and the Fill Pen's are those of the brush picked for it, whose shape alone it paints with."""
    return dict(_oanim.draw_settings())


def draw_presets():
    """The pens on the Draw tool's shelf: dicts with name, mode, line_width, category (Pens, Brushes, Erasers, Trim or
    Mine; every library brush preset is a Stroke Pen pen, the Pens group's under Pens), builtin and the
    line's settings as in draw_settings. Pick one with oanim.ops.draw.preset_load(name=...)."""
    return list(_oanim.draw_presets())


def set_draw(**values):
    """Change the Draw tool's settings by name (see draw_settings)."""
    _oanim.set_draw(values)


def quick_shape_fit(points, end, pixel=1.0):
    """Hold to Shape's fit: what a freehand line of points [(x, y)] held still at `end` becomes, as
    ops.draw.quick_shape's options (a dict: shape LINE with a and b, or ELLIPSE with center, radii, angle and
    circle), or None when it is too short to be one. pixel: layer units a screen pixel stands for."""
    d = _oanim.quick_shape_fit([tuple(p) for p in points], tuple(end), float(pixel))
    return None if d is None else dict(d)


def ink_stroke(samples, pixel=1.0, line_width=10.0, document_pixel=1.0, holds=(), **settings):
    """Runs the Stroke Pen's engine on samples [(x, y, pressure, tilt_x, tilt_y, seconds)], with settings by name
    as in draw_settings, then holds the pen still at each of `holds` (seconds), the last sample read on time. A sample whose x is nan is a frame's wait between samples (seconds its time), which may come after samples made earlier: a tablet's, heard late. A dict: live and tail (the line while
    the pen is still down, and what lifting it then would add), held (how many holds moved the line), shown (the two
    together, as the window shows them), points (the finished line), each (x, y, radius, speed); opacity, each
    point's opacity (1 unless opacity_pressure); turn, each one's stamp turn in radians (0 unless follow_pen); inputs, what the engine was given, as draw_last's samples; live_times and times, each
    live and finished point's moment (seconds). document_pixel: layer units a document pixel stands for (with pixel, the
    zoom)."""
    return dict(_oanim.ink_stroke([tuple(s) for s in samples], settings, float(pixel), float(line_width) * 0.5,
                                  float(document_pixel), [float(t) for t in holds]))


def draw_last():
    """The Draw tool's last line as it was given, to draw it again: a dict of settings (as draw_settings names
    them), pixel, half_width, document_pixel, closed, samples (as ink_stroke takes them, each frame's wait a sample
    whose x is nan), points (the finished line, each (x, y, radius, seconds, opacity)) and end_time (where a taper by
    time ended); None before any. Drawn again by ink_stroke(d["samples"], pixel=d["pixel"],
    line_width=2 * d["half_width"], document_pixel=d["document_pixel"], **d["settings"])."""
    return _oanim.draw_last()


def pen_predict(samples, ahead, max_pixels=40.0):
    """Where the line is drawn ahead of a pen's samples [(x, y, seconds)], `ahead` seconds on, at most
    `max_pixels` away (the Draw tool's prediction): (x, y)."""
    return tuple(_oanim.pen_predict([tuple(s) for s in samples], float(ahead), float(max_pixels)))


def layer_grid_lines(on=None):
    """Transform Layer's Show Grid Lines (the active layer's own grid across the viewport): whether it is
    on, after setting it to `on` when given."""
    if on is not None:
        _oanim.layer_grid_lines_set(bool(on))
    return _oanim.layer_grid_lines()


GIZMO_MODES = ('TRANSFORM', 'WARP')


def gizmo_mode(mode=None, cells=None):
    """The Transform Points and Transform Bones box's mode, TRANSFORM or WARP (and Warp's grid, `cells` each way,
    1 to 8), after setting them when given. Returns (mode, cells)."""
    if mode is not None or cells is not None:
        current = GIZMO_MODES[_oanim.gizmo_mode()] if mode is None else str(mode).upper()
        _oanim.gizmo_mode_set(GIZMO_MODES.index(current), 0 if cells is None else int(cells))
    return GIZMO_MODES[_oanim.gizmo_mode()], _oanim.warp_cells()


def text_simulate(text):
    """Type `text` (letters, not keys: for a text field or the Text tool) as the keyboard's text input
    would, handled on the next frame. Needs the window."""
    _oanim.text_simulate(str(text))


def key_press_simulate(key, ctrl=False, shift=False, alt=False):
    """Press and let go of `key` (SDL's name: "Tab", "A", "F9") as the keyboard sends it, with the
    modifiers held: through ImGui and the keymaps alike, handled on the next frames. Needs the
    window."""
    _oanim.key_press_simulate(key, bool(ctrl), bool(shift), bool(alt))


def drop_simulate(filepath, x, y):
    """Drop a file on the window at (x, y), as from Explorer (handled on the next frame): a picture,
    video or sound becomes a Media layer (starting on the frame under it in a timeline), an .oanim
    opens. Needs the window."""
    return _oanim.drop_simulate(filepath, float(x), float(y))


def file_drag_simulate(filepaths, x=0, y=0):
    """As if `filepaths` were being dragged from Explorer over the window at (x, y): the viewport and
    timeline show where they would land. An empty list ends the drag (nothing is dropped)."""
    _oanim.file_drag_simulate(list(filepaths), float(x), float(y))


def mouse_click(x, y, button=0, ctrl=False, alt=False, shift=False):
    """A click at (x, y): moves there, presses, releases (over three frames), with the keys held."""
    mouse_simulate(x, y, None, True, ctrl, alt, shift)
    mouse_simulate(x, y, button, True, ctrl, alt, shift)
    mouse_simulate(x, y, button, False, ctrl, alt, shift)
    mouse_simulate(x, y, None, True)


def debug_crash():
    """Crash Open Animate on purpose, to try its crash report (written to
    %LOCALAPPDATA%\\OpenAnimate\\crashes). Unsaved work is lost: save first."""
    _oanim.debug_crash()


def brush_settings_open(target="SHAPES", tab="SETTINGS"):
    """Open the Brush Settings window on the selected shapes' brush, or with target "TOOL" the Draw
    tool's; tab "BRUSHES" opens it on its Brushes tab (the presets)."""
    _oanim.brush_settings_open(target.upper() == "TOOL", tab.upper() == "BRUSHES")


def properties_tab(tab):
    """Show a Properties tab (in the next Properties editor drawn): "DOCUMENT", "LAYER", "MASKING",
    "MODIFIERS", "POINTS" (a drawing's point groups and selected points; "VECTOR" too) or
    "ARMATURE" (a bone layer's collections, bones and fixes; "DRAWING" is either), "SHAPES" (a drawing's
    shapes, their looks and the selected edges; "SHAPE" too), "BONE" (the active bone),
    "BONE_ACTIONS" (its actions, the fixes that follow it and a controller's spots), "CONSTRAINTS" (Bone Constraints), "REFERENCE"
    (a reference's), "CAMERA" (the picked camera's), "MEDIA" (a Media layer's), "TEXT" (a text
    layer's) or "GRADIENT" (a gradient layer's stops and spans). A tab the active layer doesn't have is kept, and shows when a layer that has it is."""
    name = tab.upper()
    if name in ("POINTS", "VECTOR", "ARMATURE"):
        name = "DRAWING"
    if name == "SHAPES":
        name = "SHAPE"
    _oanim.properties_tab(["DOCUMENT", "LAYER", "DRAWING", "MODIFIERS", "CONSTRAINTS", "REFERENCE",
                         "MASKING", "CAMERA", "MEDIA", "TEXT", "SHAPE", "BONE", "GRADIENT", "BONE_ACTIONS"].index(name))


def layer_bone_group_panel():
    """The Layer tab's Bone Group panel: None where it isn't shown (the active layer isn't a drawing inside a bone
    layer), else {"drawings": the names of the drawings it edits, the active one first, "color_active": whether its
    Bone Color is lit (the active drawing is Editable in Bone Group)}."""
    return _oanim.layer_bone_group_panel()


def properties_tabs():
    """The Properties editor's tabs for what is active, in order, as labelled ("Document", "Layer", ...)."""
    return list(_oanim.properties_tabs())


def edit_mode():
    """What edits change (`, oanim.ops.wm.edit_pose_toggle()): on frame 0 "EDIT" (the artwork and rig at rest) or
    "POSE" (a pose the animation starts from), on other frames "POSE" (keys there) or "EDIT_FRAME_0" (frame 0's
    artwork, seen from there)."""
    return _oanim.edit_mode()


def set_edit_mode(mode):
    """Set edit_mode: "EDIT" or "POSE" on frame 0, "POSE" or "EDIT_FRAME_0" on other frames. It lasts until the
    frame or the active layer changes, then goes back to EDIT on frame 0 and, on other frames, to EDIT_FRAME_0 (Edit
    Drawing) with a Frame by Frame layer active or POSE with any other."""
    _oanim.edit_mode_set(mode)


def local_view():
    """The names of the layers Local View shows on their own (/ or Numpad /) in the viewport last used (each has its
    own), or [] when it's off."""
    return list(_oanim.local_view())


def move_options():
    """The ViewportActionPanel's checkboxes for moves, as the next move will take them: "keep_poses"
    (Keep Poses), "only_bones" (Move Only Bones) and "without_children" (Move Without Children). Each
    stays as last set for the moves after it until the frame or the action being edited changes, then
    it's off again."""
    return dict(_oanim.move_options())


def overlays():
    """The Viewport Overlays of the viewport last used (each has its own; these are saved): a dict of its switches
    ("show", "grid",
    "cursor", "camera_frame", "wireframe", "points", "mask_outlines", "relationship_lines",
    "physics_ghosts", "live_physics", "bone_shapes", "guides", "annotations", "raster_selection",
    "raster_mask": the raster selection as a Mask rather than Marching Ants), "raster_mask_color"
    (r, g, b, 0 to 1), "raster_mask_opacity" (0.05 to 0.9) and "handles" ("NONE",
    "SELECTED", "SHAPE", "ALL"), "armature" ("OFF", "SELECTED", "ON"), "point_size" and "handle_size"
    (pixels across, 2 to 24)."""
    return dict(_oanim.overlays())


def workspaces():
    """The workspaces as they are shown and saved with the file (without a window, as the file has them): a dict of
    "list" (each workspace: "name", "kind", its "areas" with their "id", editor "type" and settings, and once it was
    shown its "layout": parts split "X" or "Y" at a ratio, or the areas there), "active" (the one shown) and "viewport"
    (the id of the viewport last used)."""
    import json
    return json.loads(_oanim.workspaces())


def ui_open():
    """Panels and folding rows the project keeps open or folded (saved with it), by
    "<editor>/<panel>" ("Properties/Transform", "Timeline/<row>", "Viewport Overlays/Guides"): only
    those not at their default."""
    return dict(_oanim.ui_open())


def set_ui_open(key, open=True):
    """Open or fold a panel as clicking its header does (kept by the project)."""
    _oanim.set_ui_open(key, bool(open))


def layers_rows():
    """The Layers editor's rows top first, as (name, level, id): every open group's layers, 22 pixels a row."""
    return [tuple(r) for r in _oanim.layers_rows()]


def layers_drop(layer, x, y, apply=False):
    """Where `layer` (a Layer or its id) dragged in the Layers editor to (`x`, `y`) lands, its rows 22 pixels tall from
    y 0 and each level 17.6 pixels in from x 0 (layers_rows): a dict with `target` and `where` (-1 above, 1 below, 0 into
    a group at its top), `into`, the line's `line_x`/`line_y`, `closed_group` (held there, it opens), `valid`, `stays`,
    `leaves` (out of its group) and `words`, what the dragged name says. With `apply`, dropped there (`moved`)."""
    return dict(_oanim.layers_drop(int(getattr(layer, "id", layer)), float(x), float(y), bool(apply)))


def properties_panel_open(tab, title, default_open=True):
    """Whether Properties' panel `title` shows open on tab `tab` (its label, "Bone"): each tab keeps its own, kept
    as "Properties/<tab>/<title>"; one a tab hasn't kept starts as the file's older "Properties/<title>"."""
    return _oanim.properties_panel_open(tab, title, bool(default_open))


def properties_panel_order(tab):
    """Properties' tab `tab`'s cards, top first, as kept: the file's dragged order, else the built-in layout's."""
    return list(_oanim.properties_panel_order(tab))


def set_properties_panel_order(tab, names):
    """Put tab `tab`'s cards in order `names` (top first), as dragging them does; [] goes back to the built-in one."""
    _oanim.set_properties_panel_order(tab, list(names))


def properties_panel_click(tab, title, open, default_open=True):
    """Open or fold Properties' panel `title` on tab `tab`, as clicking its header there does."""
    _oanim.properties_panel_click(tab, title, bool(default_open), bool(open))


def layer_eyedropper_pick(layer, shift=False):
    """Click a layer (a Layer or its id) while a layer eyedropper is on, as a Layers editor row is: the one
    mask.pick starts, say. `shift` held, a mask's stays out for another layer. Whether one was on."""
    return _oanim.layer_eyedropper_pick(int(getattr(layer, "id", layer)), bool(shift))


def set_overlay(name, on=True):
    """Set a Viewport Overlays setting of the viewport last used: a switch by name to True or False, "handles"
    / "armature" to one of their values, "point_size" / "handle_size" to pixels (2 to 24), "raster_mask_color" to
    (r, g, b) or "raster_mask_opacity" to 0.05 to 0.9."""
    if name in ("point_size", "handle_size", "raster_mask_opacity"):
        _oanim.set_overlay(name, float(on))
    elif name == "raster_mask_color":
        _oanim.set_overlay(name, tuple(float(v) for v in on))
    else:
        _oanim.set_overlay(name, on if isinstance(on, str) else bool(on))


def last_operation():
    """The operator the ViewportActionPanel adjusts, as (idname, args, editor it ran in), or None
    when there's nothing to adjust (the last action wasn't one with options, or something changed
    since)."""
    return _oanim.last_operation()


def last_operation_note():
    """What the operator the ViewportActionPanel adjusts said it did, as the panel shows it under its options
    ("12 points removed"), or "" when it said nothing or there's nothing to adjust."""
    return _oanim.last_operation_note()


def redo_last(**args):
    """Run the last operation again with some options changed, as changing them in the
    ViewportActionPanel does (its step is undone first). Returns "FINISHED" or "CANCELLED"."""
    last = _oanim.last_operation()
    if last is None:
        return "CANCELLED"
    merged = dict(last[1])
    merged.update({k: ("1" if v is True else "0" if v is False else str(v)) for k, v in args.items()})
    return _oanim.redo_last(merged)


def properties_flash():
    """What the Properties editor was last asked to show (a key's property picked in the timeline's
    Keyed Here list), until it has: (tab asked for, -1 once taken; layer id; channel path; panel)."""
    return _oanim.properties_flash()


def proportional_editing():
    """The viewport's proportional editing (O): (on, falloff, connected, size). falloff: SMOOTH,
    SPHERE, ROOT, INVERSE_SQUARE, SHARP, LINEAR, CONSTANT or RANDOM."""
    return tuple(_oanim.proportional_editing())


def set_proportional_editing(on=True, falloff="SMOOTH", connected=False, size=0.2):
    """Set proportional editing: G R S on points drag the points within `size` (document units)
    of the selection too, by the falloff; connected=True only along the curves."""
    _oanim.set_proportional_editing(on, falloff.upper(), connected, size)


def onion_frames():
    """The frames onion skins show ghosts on for the layers being edited (none with onion skins off):
    dicts with frame, after (else before) and distance (1 for the nearest on its side). The settings are
    the document's: onion_skin, onion_style (FADED or WIREFRAME), onion_tint and onion_opacity (0-1, for faded
    ghosts), onion_mode (KEYFRAMES or FRAMES), onion_before, onion_after, onion_step, onion_fade, onion_all_layers."""
    return _oanim.onion_frames()


def motion_paths_traced():
    """The labels of every path traced now, shown or not: with doc.path_show_all off only the active one is drawn
    (motion_path_active), and anim.motion_path_active_set, _next and _previous choose it."""
    return list(_oanim.motion_paths_traced())


def motion_path_active():
    """The label of the active path: the one shown with doc.path_show_all off. None with nothing traced."""
    return _oanim.motion_path_active()


def motion_paths(kept=False):
    """The motion paths drawn now (none with doc.motion_paths off): dicts with label, layer, pinned, head, color,
    first (the frame of points[0]), points (where it is on each frame, as drawn: relative to doc.path_relative),
    speed (0 still to 1 its fastest, per frame), keys, runs (the dots as drawn, frames held still making one: each
    (first frame, frames, the frame a click on it takes, its key's where it holds one)), handles (each key's path handles as the Motion Path tool shows
    them once selected: dicts with frame, in and out, as drawn, None for a side not shown), speed_colors ((still,
    fast) rgb), dot_colors (each dot's rgba as drawn, by doc.path_dot_colors; with the Motion Path tool's Edit Path, the path's own) and overshoot (the frames past their key
    or back before their start, the path dashed there). They trace the selected
    bones (tip, or head) or points of the layers being edited, else those layers' origins, and pinned ones. With
    kept, what they are worked out from is kept while the document stays the same, as the viewport keeps it."""
    return _oanim.motion_paths(bool(kept))


def motion_path_surface_ghost():
    """Surface Smooth's ghost on the paths, as the Motion Path tool shows it with that brush: the segments of the
    paths' line whose fit differs from it, each a dict with "fit" and "now", four (x, y) Bezier points (document
    space) each. Uses the tool's Surface Smooth settings (Lump Sensitivity)."""
    return [{"fit": [tuple(p) for p in s["fit"]], "now": [tuple(p) for p in s["now"]]}
            for s in _oanim.motion_path_surface_ghost()]


def motion_path_range():
    """(first, last): the frames the paths cover, path_before keys back to path_after keys ahead (or all with
    path_all); what Alt Space plays. None with nothing to trace."""
    return _oanim.motion_path_range()


def motion_path_controls(kept=False):
    """The control points the Motion Path tool draws on the paths shown: dicts with layer (its path's), end (the key
    ending the stretch), index, near_frame, at (where it is), curve (where the path is on near_frame), in_tip and
    out_tip. With kept, the places they come from are kept while the document stays the same, as the viewport keeps
    them."""
    return _oanim.motion_path_controls(bool(kept))


def motion_path_places():
    """{"places": how many places of a target its paths' handles and control points were worked out at since
    motion_path_places_clear (each a whole frame of the document, on a copy), "threads": the most threads one batch of
    them was shared over, "frames": frames of the paths worked out on copies, "copies": whole copies of the document
    made to work places out on or to edit a path on another frame, "fits": timing curves fitted to speeds, "offsets":
    frames of paths placed from their keys with what actions add to their bones kept from frames worked out before,
    "drawing_walks": whole drawings looked over to say whether they are keyed or which channel leads them}. For tests
    of what editing a path costs."""
    return _oanim.motion_path_places()


def motion_path_places_clear():
    _oanim.motion_path_places_clear()


def motion_path_drawings_kept(on=True):
    """Whether what a drawing's channels say as a whole (keyed or not, which leads its timing) is kept between frames
    for the timing chart and the Path Timing editor (on when the app starts), or worked out again on every ask. For
    tests comparing the two; motion_path_places()["drawing_walks"] counts the drawings looked over whole."""
    _oanim.motion_path_drawings_kept(bool(on))


def motion_paths_hold():
    """Holds the motion paths as they are worked out now, for motion_paths_held_slid(); returns how many."""
    return _oanim.motion_paths_hold()


def motion_paths_held_slid():
    """The held paths slid along their lines to the timing now, as the viewport slides them while a timing drag goes
    on (each slide from the last, held for the next): dicts with label, first, points and shape (each frame's line
    from the dot before, as drawn). None where they can't be slid (something besides their timing changed), and the
    viewport works them out again."""
    return _oanim.motion_paths_held_slid()


def motion_path_own_from_keys(on=True):
    """Whether motion paths take their shortcuts (on unless a test compares them with working everything out on
    copies): Own Motion takes a point's or a layer's own values on each frame from its keys where nothing else moves
    them, with no copy of the document worked out; a layer's origin is placed with no copy; a point is placed by
    itself, not with every point of its layer."""
    _oanim.motion_path_own_from_keys(bool(on))


def profile_enable(on=True):
    """Starts (or stops) timing where the UI's frames go, for profile(). Off when the app starts."""
    _oanim.profile_enable(bool(on))


def profile(frames=60):
    """Where the UI's last `frames` frames went since profile_enable: [(section, mean ms per frame, slowest ms,
    calls)], slowest first; "frame" is the whole frame. For finding what makes an edit slow."""
    return _oanim.profile(int(frames))


def profile_frames(frames=60):
    """The last `frames` frames one by one, oldest first: [{section: ms}], "frame" the whole frame. A frame slower
    than the rest shows what it spent its time on, which profile()'s means hide."""
    return _oanim.profile_frames(int(frames))


def profile_clear():
    _oanim.profile_clear()


def deform_counts():
    """How much of the deforms' dearest work was done since deform_counts_clear, on every thread: {"points" placed,
    "cell_solves" (a point placed in a four-sided cell by Newton's method), "cell_measures" (a point measured against a
    cell's outline to pick its cell), "side_tests" (the nearest place on a cell's side looked for), "builds" made,
    "builds_shared" (built for another drawing already)}. For tests of what bending costs."""
    return _oanim.deform_counts()


def deform_counts_clear():
    _oanim.deform_counts_clear()


def evaluated_together(layers, render=False):
    """The layers' drawings bent side by side on the CPU's cores, as a render bends the drawings it shows:
    ([(points [(x, y)], handles [(in_x, in_y, out_x, out_y)] of every curve point)] in the layers' order, how many
    threads took part). Each the same as on its own (Layer.evaluated). For tests."""
    made, threads = _oanim.layers_evaluated_together([layer.id for layer in layers], render)
    return [([tuple(p) for p in points], [tuple(h) for h in handles]) for points, handles in made], threads


def profile_frame_end():
    """Closes a frame of the profile by hand (a background run draws none)."""
    _oanim.profile_frame_end()


def motion_path_snapshot():
    """The kept paths (lists of (x, y)) drawn faintly to compare against (anim.motion_path_snapshot)."""
    return _oanim.motion_path_snapshot()


def playback_next(frames, reverse=False, loop=True):
    """(frame, stopped): where playback goes `frames` on from the frame shown, within the frames that play (the
    Preview Range while it is on, else Start to End), wrapped when loop, else held at the end with stopped True."""
    return tuple(_oanim.playback_next(frames, reverse, loop))


def play_range():
    """(playing, first, last): the frames Play Path Range loops (0, 0 when playing everything)."""
    return tuple(_oanim.play_range())


def onion_wires():
    """The ghosts as wireframes (onion_style WIREFRAME; vector layers only): dicts with frame, after and lines (each a list of (x, y) in
    document space, one per curve)."""
    return _oanim.onion_wires()


def onion_colors():
    """The onion skins' colours: a dict with before and after, each (r, g, b, a) 0-1."""
    return _oanim.onion_colors()


def set_onion_colors(before=None, after=None):
    """Set the onion skins' before and/or after colour: (r, g, b) or (r, g, b, a), 0-1."""
    _oanim.set_onion_colors(before, after)


def time_together_linked():
    """Time Together (oanim.data.document.time_together): the channels the selected keys carry along when moved or
    retimed, those marked with a chain in the timeline, as (layer id, channel path) pairs."""
    return [tuple(x) for x in _oanim.time_together_linked()]


def motion_path_timing():
    """The timeline's timing chart: for each thing the paths trace, a dict with "label" and "stretches", each a dict
    with "start" and "end" frames and "progress", how far along its path (0-1 by length) it is on each frame from start
    to end."""
    return _oanim.motion_path_timing()


def timing_chart_rows():
    """The timeline's timing chart rows, by label: one, the path of the stretch picked (teal), else none (hidden)."""
    return list(_oanim.timing_chart_rows())


def timing_chart_ticks_editable():
    """Test hook: whether the timeline's timing chart lets its ticks be picked and slid with the Motion Path tool's
    brush now chosen (every brush)."""
    return _oanim.timing_chart_ticks_editable()


def motion_path_timing_panel():
    """The stretch the Path Timing editor shows: a dict with "label", "layer", "start", "end", "progress" (as
    motion_path_timing gives them), "bone" and "head" (whose path) and "of" ((n, count): with picks in different stretches, which of them it shows; else None),
    "channel" (its path, for a channel's timing picked in its row, with no motion path; else "") and "still" (one value all
    through, so the curve changes nothing), or None."""
    return _oanim.motion_path_timing_panel()


def field_affected_by(layer, path, component=-1):
    """Test hook: a field's Affected By rows, as its right-click menu lists them: dicts with "kind" ("OWN", then
    "ACTION_BONE", "KNOB", "FIX", "ACTION" or "DRIVER"), "name" and "detail" (as shown), and "layer", "bone" and
    "action" (where clicking it goes). Empty when nothing but its own keys moves it."""
    return list(_oanim.field_affected_by(getattr(layer, "id", layer), path, int(component)))


def field_driver_look(layer, path, component=-1):
    """Test hook: how a field shows its drivers, (look, linked): look "NONE", "DRIVEN" (purple: a 2-Way Link's driven
    side too) or "BROKEN" (red); linked: either side of a 2-Way Link (the link icon in the field)."""
    return tuple(_oanim.field_driver_look(getattr(layer, "id", layer), path, int(component)))


def field_affected_summary(layer, path, component=-1):
    """Test hook: the field's tooltip line, "Moved by 2 action bones, 1 fix", or ""."""
    return _oanim.field_affected_summary(getattr(layer, "id", layer), path, int(component))


def field_affected_count(layer, path, component=-1):
    """Test hook: the number left of Affected By's arrow (what moves the field, its own value not counted), or None
    where the field has no Affected By (a setting that can't be animated). 0 opens an empty submenu."""
    return _oanim.field_affected_count(getattr(layer, "id", layer), path, int(component))


def field_affected_empty_text(path):
    """Test hook: the line Affected By shows when nothing moves the field, "Nothing else moves this bone"."""
    return _oanim.field_affected_empty_text(path)


def collection_selected_change(rig, collection, assign=True):
    """Test hook: what a Collections row's Assign Selected (assign=False: Unassign Selected) would change, as the
    row's right-click menu shows it right of the item: "2 bones, 1 drawing", or "" (the item greyed)."""
    return _oanim.collection_selected_change(getattr(rig, "id", rig), collection, bool(assign))


def collection_layers_change(layer, collection, assign=True):
    """Test hook: what a Layer tab chip's Assign Selected (assign=False: Unassign Selected) would change for `layer`
    (a layer or its id) and the layers picked in the Layers editor: "2 layers", or "" (the item greyed)."""
    return _oanim.collection_layers_change(getattr(layer, "id", layer), collection, bool(assign))


def bone_drawn_as(rig, bone):
    """Test hook: how the viewport draws (and picks) bone `bone` (a name) of bone layer `rig`: "PIN", "CUSTOM" (its
    Custom shape's drawing, a pin's too), "CONTROLLER" or "BONE"."""
    return _oanim.bone_drawn_as(getattr(rig, "id", rig), bone)


def field_affected_go(layer, path, index, component=-1):
    """Test hook: clicks row `index` of the field's Affected By."""
    _oanim.field_affected_go(getattr(layer, "id", layer), path, int(component), int(index))


def select_box_kind(shift=False, ctrl=False, alt=False, transform_bones=False):
    """Test hook: what a select box dragged with these keys held does, and how it shows while dragged: "SET" (a new
    selection), "ADD" (Shift; a "+" by the corner) or "REMOVE" (Ctrl, or Alt in the Transform tool's box over bones,
    `transform_bones`; red and dashed, a "-"). Ctrl wins over Shift."""
    return _oanim.select_box_kind(bool(shift), bool(ctrl), bool(alt), bool(transform_bones))


def overlay_colors(layer, left=(0.0, 0.0, 0.0), right=(1.0, 1.0, 1.0), split=0.0, pixel=0.01, handles=False,
                   wireframe=""):
    """Test hook: the colours ("#RRGGBB") the wires and points of `layer` (a layer or its id) and the motion paths'
    line pieces take over a canvas that is `left` left of x = `split` and `right` from there on, at `pixel` document
    units a pixel. {"wires": [{a, b, color, width}], "points": [{at, color}], "paths": [{label, pieces: [{a, b, color,
    dashed}]}]}. A wire's "color_b" is its colour at b when it fades (else None). With handles=True, every handle too.
    wireframe="PLAIN" or "RANDOM": as Wireframe draws a layer that isn't being edited, in Random Wire Colors or not.
    """
    return _oanim.overlay_colors(getattr(layer, "id", layer), tuple(left), tuple(right), float(split), float(pixel),
                                 bool(handles), str(wireframe))


def controller_boxes_shown(layer):
    """Test hook: each 2 Axis Controller of a bone layer by name, whether the viewport shows its box (Show Box, as
    it is picked now); its knob always shows."""
    return dict(_oanim.controller_boxes_shown(int(getattr(layer, "id", layer))))


def overlay_drawing_identity(layer):
    """Test hook: what the viewport's overlays key a layer's drawing by: it changes with what is picked in it, even
    when nothing records an undo step, so the handles shown follow the picks at once."""
    return _oanim.overlay_drawing_identity(int(getattr(layer, "id", layer)))


def motion_path_press_kind(on_handle=False, on_path=False, thing_under=False):
    """Test hook: what a left press with the Motion Path tool's Edit brush does, from what is under it: "HANDLE",
    "PATH" (a key or dot, the frame shown's too, over a bone or not), "PICK" (a bone or point off the paths) or
    "DESELECT"."""
    return _oanim.motion_path_press_kind(bool(on_handle), bool(on_path), bool(thing_under))


def motion_path_press_taken(brush, on_key=False, alt=False):
    """Whether a left press on a path's key (on_key) or dot is the brush's to take: EDIT (Edit Path) takes keys and
    Alt's presses, EDIT_TIMING only dots, never with Alt."""
    return _oanim.motion_path_press_taken(str(brush), bool(on_key), bool(alt))


def motion_path_vector_under(x, y, zoom=100.0):
    """Test hook: whether a point, a shown handle or (outside Points mode) a line of the drawings being edited is at
    document point (x, y): there the Motion Path tool's Edit brush edits the drawing as the Select tool does."""
    return _oanim.motion_path_vector_under(float(x), float(y), float(zoom))


def path_hover_quiet_update(moving, x, y):
    """Test hook: one frame of the motion path dots' hover with the mouse at screen (x, y), `moving` whether something
    is being moved; returns whether the hovered dot's ghost is held back (from a move until the mouse moves on)."""
    return _oanim.path_hover_quiet_update(bool(moving), float(x), float(y))


def layer_gizmo_finish(name="Move Layer"):
    """Test hook: the Transform Layer box's drag done, after the layer's transform was changed: its undo step (with
    the Motion Path tool's Edit Layer, keyed whatever Auto Keying says)."""
    _oanim.layer_gizmo_finish(str(name))


def layer_box():
    """Test hook: the Transform Layer tool's box: {"layers": ids, the active one first, "turn": how far its space is
    turned (degrees), "lo", "hi", "pivot": in that space}."""
    return _oanim.layer_box()


def layer_box_drag(mode, start, end, handle=-1, shift=False, alt=False, ctrl=False):
    """Test hook: a drag of that box from document point `start` to `end`: "G" moves, "R" turns, "S" scales by a
    `handle` (0-3 the corners from bottom left anticlockwise, 4-7 the bottom, right, top and left sides), "K" shears
    by a side (4-7), "P" moves the pivot. Its undo step is made."""
    return _oanim.layer_box_drag(mode, handle, start[0], start[1], end[0], end[1], bool(shift), bool(alt), bool(ctrl))


def box_gizmo(inputs):
    """Test hook, in the background only: the mouse and keys on the Transform tool picked's box, a frame each (an 800 by
    600 viewport, the document's origin in its middle, 100 pixels a unit). `inputs`: dicts with x and y (pixels) and any
    of down, ctrl, shift, alt, escape, seconds. What each frame showed: dicts with "drawn", "handles" (bottom left, top
    left, top right, bottom right, left, right, top, bottom), "knob", "pivot", "distort" (the handle in Distort's colour,
    -1), "distort_line", "readout", "cursor" ("turn", "shear", "move", "hand" or ""), "cursor_degrees" and "stop" (what
    a turn stopped on: -1 nothing, else how many places it fits)."""
    return _oanim.box_gizmo([(float(i["x"]), float(i["y"]), bool(i.get("down")), bool(i.get("ctrl")), bool(i.get("shift")),
                              bool(i.get("alt")), bool(i.get("escape")), float(i.get("seconds", 1.0))) for i in inputs])


def box_fit_stops(places):
    """For tests: the angles (degrees) at which a box round `places` fits them, each with the one or two places its top
    is on: [(degrees, [(x, y), ...]), ...]."""
    return _oanim.box_fit_stops([(float(x), float(y)) for x, y in places])


def cursor_image(sign, degrees=0.0, size=32):
    """For tests: the Transform boxes' cursor ("turn", "shear" or "move"), the Shape tool's ("plus") or B's ("cross"), turned clockwise: RGBA bytes, `size` pixels each
    way."""
    return _oanim.cursor_image(str(sign), float(degrees), int(size))


def cursor_shown():
    """For tests: the app's own cursor shown on the last frame ("turn", "shear", "move", "plus", "cross"), "hidden" where a
    tool draws its own, "" for the system's or ImGui's. Only a window shows one."""
    return _oanim.cursor_shown()


def motion_path_pick(x, y, zoom=100.0, extend=False, apply=True):
    """Test hook: the Motion Path tool's pick at document point (x, y): whether a bone or point is there; with
    apply, picks it (extend adds), as its click does."""
    return _oanim.motion_path_pick(float(x), float(y), float(zoom), bool(extend), bool(apply))


def select_press_grab(x, y, zoom=100.0, shift=False, ctrl=False, drag=False):
    """Test hook: what pressing the Select tool at document point (x, y) grabs, dragging it then moving it as G does,
    as [(layer id, [points])] (empty: the drag box-selects); zoom is pixels per unit. With drag=True it is picked as a
    drag picks it (alone, unless already picked) and the result is every edited layer's selected points."""
    return [(layer, list(points)) for layer, points in
            _oanim.select_press_grab(float(x), float(y), float(zoom), bool(shift or ctrl), bool(drag))]


def select_press_takes(x, y, zoom=100.0):
    """Test hook: what pressing the Select tool at document point (x, y) takes: "HANDLE" (a shown handle, dragged at
    once), "POINT" or "" (nothing: a box); zoom is pixels per unit. A handle wins only when clearly nearer than any
    point."""
    return _oanim.select_press_takes(float(x), float(y), float(zoom))


def handle_ends_shown(layer, curve=0):
    """Test hook: where the viewport draws (and picks) each handle's end of curve `curve`, [((in_x, in_y), (out_x,
    out_y)), ...] in layer space as posed: through a deform, as bent at its own point."""
    return [(tuple(a), tuple(b)) for a, b in _oanim.handle_ends_shown(layer.id, int(curve))]


def select_click(x, y, zoom=100.0, shift=False, ctrl=False):
    """Test hook: the Select tool's click at document point (x, y) (zoom pixels per unit): the nearest point within
    reach is picked (and made the active point), or a shown handle clearly nearer than any point (in Edges mode the
    line); shift adds, ctrl takes away."""
    _oanim.select_click(float(x), float(y), float(zoom), bool(shift), bool(ctrl))


def points_shown(layer):
    """Test hook: where the viewport draws (and picks) each of the layer's points, [(x, y), ...] in layer space as
    posed (through its bones and deforms)."""
    return [tuple(p) for p in _oanim.points_shown(layer.id)]


def places_shown(layer, point, places):
    """Test hook: where the layer's stack shows point `point` were it stored at each of `places` (layer space)."""
    return [tuple(p) for p in _oanim.places_shown(layer.id, int(point), [tuple(p) for p in places])]


def points_panel():
    """Test hook: what Properties' Selected Points shows (None when it doesn't): label ("Position"), median
    (x, y), the average of where the points show, count, key and width_key (0 not animated, 1 animated, 2 every point keyed here),
    width, opacity, and weights, the one picked point's [(bone name, weight)] (None unless one point is picked inside
    a bone layer with bones)."""
    return _oanim.points_panel()


def shape_card_edit(layer, shape, field, value, push=True):
    """Test hook: the Shape card's `field` ("has_fill", "has_outline", "fill_rule" 0-2, "fill" or "line" (r, g, b, a),
    "line_width") set on `layer`'s shape `shape` (an index) as the card sets it: every other picked shape (in the layers
    being edited, sub shapes left out) takes it too, in the card's undo step (none without `push`, as mid-drag)."""
    v = list(value) if isinstance(value, (list, tuple)) else [value]
    return bool(_oanim.shape_card_edit(int(layer.id), int(shape), str(field), [float(x) for x in v], bool(push)))


def points_panel_drag(field, values, during=None):
    """Test hook: a Transform field of Selected Points ("x", "y", "rotation", "scale_x", "scale_y") dragged through
    `values`, each update shown from the drawings as the drag began, `during()` after each but the last, which is let
    go as one undo step. False when the panel isn't shown."""
    return bool(_oanim.points_panel_drag(str(field), [float(v) for v in values], during))


def bone_rotate_drag(steps, confirm=True, at=(0.0, 0.0), during=None):
    """R on the picked bones (and the points picked with them) as the drag does it: one update turned each of `steps`
    degrees from where it began, `during(degrees)` called after each, then confirmed (or cancelled). False when no drag
    starts."""
    if not _oanim.bone_rotate_drag_begin(float(at[0]), float(at[1])):
        return False
    last = 0.0
    for d in steps:
        last = float(d)
        _oanim.bone_rotate_drag_update(last)
        if during:
            during(last)
    return _oanim.bone_rotate_drag_end(last, bool(confirm))


def bone_drag(at, steps, alt=False, zoom=100.0, confirm=True):
    """Test hook: on the active bone layer, the Select tool's press at document point `at` dragged through each of
    `steps` (document points), `alt` held, then let go (or cancelled): the bone pressed on is picked alone first
    unless it is already. Routed as the viewport routes the press: with `alt` one a layer pick takes (Alt picks a layer
    from any tool) is handed over to the drag as it moves. False when the press takes no bone (empty space, or a point
    over a bone's body: a box or the point's own drag)."""
    if not _oanim.bone_drag_begin(float(at[0]), float(at[1]), float(zoom), bool(alt)):
        return False
    last = at
    for s in steps:
        last = s
        _oanim.bone_drag_update(float(s[0]), float(s[1]), bool(alt))
    return _oanim.bone_drag_end(float(last[0]), float(last[1]), bool(confirm))


def bone_press(x, y, zoom=100.0, transform_tool=False, shift=False):
    """Test hook: on the active bone layer, the Select tool's press at document point (x, y) on a controller's knob
    (True when it was on one; the drag after is left out), or with transform_tool the Transform tool's click on its
    bones (Shift adds)."""
    return bool(_oanim.bone_press(float(x), float(y), float(zoom), bool(transform_tool), bool(shift)))


def canvas_hash(rgba, width, height, background=0.0):
    """Test hook: the fingerprint the viewport takes of a canvas read back (bytes, RGBA); the same picture, the same
    one, so a click that only picks something doesn't make the overlays work their colours out again."""
    return _oanim.canvas_hash(bytes(rgba), int(width), int(height), float(background))


def canvas_at(x, y):
    """What the viewport's last canvas read back shows at document point (x, y), (r, g, b), or None (none read yet,
    as in a background run)."""
    return _oanim.canvas_at(float(x), float(y))


def click_reach():
    """Preferences' Click Reach: how far a click still takes a point, handle or line, times the usual reach."""
    return _oanim.click_reach()


def set_click_reach(factor):
    """Sets Preferences' Click Reach (0.5 to 3; not saved in background runs)."""
    _oanim.set_click_reach(float(factor))


def set_display_scale(scale):
    """Test hook: the display's scale (as a 200% screen is 2), which click reaches are multiplied by."""
    _oanim.set_display_scale(float(scale))


def path_dot_under_handles(x, y, lines):
    """Test hook: whether a motion path dot at pixel (x, y) is left out because a handle line ((ax, ay, bx, by) pixels)
    covers it, so a handle lying along the path reads as one bar."""
    return _oanim.path_dot_under_handles(float(x), float(y), [tuple(map(float, l)) for l in lines])


def path_handle_colors(tip_picked, under=None):
    """Test hook: a motion path handle's line in runs (from, to, "#RRGGBB"), key (0) to tip (1); `under`: the colour
    (r, g, b, 0-1) drawn under all of it (None: nothing read back)."""
    return _oanim.path_handle_colors(bool(tip_picked), None if under is None else tuple(under))


def motion_path_handle_picks():
    """The path handles picked with the Motion Path tool's Edit (anim.motion_path_handle_select): dicts with layer,
    bone, point (ids, 0 for none), head, frame and out (the handle toward the next key), or control (>= 0: that
    control point of the stretch ending on frame). Handles never with keys or dots; control points with keys too (L,
    Shift click)."""
    return _oanim.motion_path_handle_picks()


def motion_path_handles_pivot():
    """Where R and S (anim.motion_path_keys_transform, or R / S in the viewport) turn and scale the path handles picked
    about, as drawn: control points picked, their middle (with keys selected too, the middle of them all); else the
    first pick's own point (a control point handle's control point, a key handle's key). None with nothing picked."""
    return _oanim.motion_path_handles_pivot()


def motion_path_under_set(layer=None, bone=0, point=0, head=False, frame=0, end=0):
    """Put the mouse over a path for L and Shift L (anim.motion_path_select_linked_pick), as the viewport does when it
    draws the paths with the mouse over one (a background run draws none): what it traces (layer, bone, point ids) and
    the frame of the dot or key under it, or `end`, the key ending the stretch of a control point under it. layer=None:
    over no path."""
    _oanim.motion_path_under_set(int(layer or 0), int(bone), int(point), bool(head), int(frame), int(end))


def motion_path_under():
    """The path under the mouse, as last drawn (see motion_path_under_set): a dict with layer, bone, point, frame and
    end, or None."""
    return _oanim.motion_path_under()


def timing_picks():
    """The Path Timing graph's Edit mode picks: a dict with picks (a list of (point index, "POINT", "IN" or "OUT")),
    active (the Point row's point, -1 for none) and end (the frame of the key ending the stretch they are on)."""
    return _oanim.timing_picks()


def motion_path_dots():
    """The dots selected between keys with the Motion Path tool's Edit: dicts with layer, bone, point (ids, 0 for
    none), head, frame and channel (a channel's path, for a stretch picked in a row with no motion path; else ""). Keys selected are the timeline's (keyframes()' "selected")."""
    return _oanim.motion_path_dots()


def path_brush_settings():
    """The Motion Path tool's brush: {"brush": "EDIT", "GRAB", "SMOOTH" or "BLEND_SPEED", its "radius" (screen
    pixels) and "strength" (Edit's: its Shift brush's, Blend Speed's), "brushes" (each brush's own (radius, strength)),
    for sliding dots with Edit "proportional", "proportional_size" (frames) and "falloff", the timing chart's and
    Path Timing graph's reach ("chart_size", "graph_size", frames) and the Shift click blend's last settings ("blend":
    (smoothing, repeat, radius)). Set with oanim.ops.anim.motion_path_brush_set(brush=..., radius=..., strength=...,
    proportional=..., proportional_size=..., falloff=..., chart_size=..., graph_size=...)."""
    return _oanim.path_brush_settings()



def editor_types():
    """The editor types an area can show, as its editor menu lists them."""
    return _oanim.editor_types()


def timing_resize(radius, per_frame, moves):
    """F sizing the Path Timing graph's brush from radius frames (per_frame pixels each), the mouse starting at
    (0, 0): the radius at each mouse position in moves, a list of (x, y)."""
    return _oanim.timing_resize(radius, per_frame, moves)


def path_timing_graph_height(room, wide, least):
    """The Path Timing graph's height in pixels, with room pixels over its controls, wide pixels across and at least
    least: never taller than it is wide."""
    return _oanim.path_timing_graph_height(room, wide, least)


def sculpt_settings():
    """The Sculpt tool's settings: a dict with brush (GRAB, PUSH, SMOOTH, THICKNESS, PINCH, TWIST,
    SURFACE_SMOOTH), preset (the shelf's preset it was picked from), radius (screen pixels), strength (0-1),
    falloff (SMOOTH, SPHERE, CONSTANT), pressure_radius, pressure_strength, selected_only and
    surface_sensitivity (Surface Smooth's Lump Sensitivity: 0-1 with no top, how big a lump it takes out; 1 is a
    tenth of the canvas's height, whatever its resolution), and Dyntopo's: dyntopo (on or off), decimate (when a stroke ends,
    take out the points the line keeps its shape without) and resolution (points per unit of each layer's own space,
    following the layer's scale: Decimate and Simplify keep the line to within a tenth of a step; a stroke adds points
    at the brush's own spacing)."""
    return _oanim.sculpt_settings()


def sculpt_dyntopo_cell(layer, resolution):
    """One Dyntopo Resolution step on the layer (its id) as it shows, in document space: ((x, y), (x, y)), the ghost
    grid cell's sides along the layer's own x and y, scaled, turned and stretched as the layer and its groups are."""
    return _oanim.sculpt_dyntopo_cell(int(layer), float(resolution))


def sculpt_dyntopo_blocked(layer):
    """Why Dyntopo can't work on the layer (its id): "" when it can, else the reason the header gives (a reference,
    X Mirror on, its points or handles keyed in the main timeline or an action...)."""
    return _oanim.sculpt_dyntopo_blocked(int(layer))


def set_sculpt(**values):
    """Change the Sculpt tool's settings by name (see sculpt_settings), as its header does."""
    _oanim.set_sculpt(values)


def sculpt_presets():
    """The sculpt brush presets on the shelf: dicts with name, brush, radius, strength, falloff,
    category (Move, Shape or Mine) and builtin. Pick one with oanim.ops.sculpt.preset_load(name=...)."""
    return list(_oanim.sculpt_presets())


def timeline_rows(changed=False):
    """The timeline's channel rows, every one open: (depth, name, red, pinned) for each, red for a
    pinned row, a picked bone's rows and the Selected Points, pinned for a pinned property's row; with
    changed=True a fifth, changed: a reference's channel it took over from its original (drawn teal).
    The rows are Summary, Pinned, then the layers in the Layers editor's order and nesting, each with
    its channels, Drawing or Points, Bones and clips, then Camera and Simulation."""
    keys = ("depth", "name", "red", "pinned", "changed")
    rows = [tuple(r[k] for k in keys) for r in _oanim.timeline_rows(False)]
    return rows if changed else [r[:4] for r in rows]


def timeline_key_header():
    """Test hook: the timeline header's key group: {"parts": [...] in order, "editing": whether it
    edits keys rather than setting new keys', "mode": "NEW" (grey), "SELECTED" (red: the selected keys, with any
    picks' stretches), "PATH" (teal: the selected stretch, the one the Motion Path tool's picked dots, keys and
    handles are in, "picked" True; with nothing picked the stretch under the playhead of the path being edited) or
    "STRETCHES" (grey: picks in different stretches, all edited; "label" "N stretches"); "label" and "span" (start,
    end) say which, "targets" whose stretch it is ((layer, bone, head, point) each), "color": (r, g, b)}."""
    return dict(_oanim.timeline_key_header())


def timeline_key_header_call(idname, **args):
    """Test hook: run operator `idname` (e.g. "anim.keys_interpolation_set", interp="LINEAR") as the timeline's key
    header does: on what it edits now (timeline_key_header's mode). True when it finished."""
    return _oanim.timeline_key_header_call(idname, {k: str(val) for k, val in args.items()})


def interp_bezier_fit(interp, ease="QUAD"):
    """Test hook: the Bezier handles (x1, y1, x2, y2) the settings graph shows for a mode, or None where two handles
    can't shape it."""
    return _oanim.interp_bezier_fit(interp, ease)


def timeline_key_menu(row, frame):
    """Test hook: the top level of the right-click menu on timeline row `row`'s key at `frame` (an index into
    timeline_row_details(as_shown=True)), as [(label, enabled)]."""
    return [(label, enabled) for label, enabled in _oanim.timeline_key_menu(int(row), int(frame))]


def timeline_key_press(row, frame, to_frame=None, *, ctrl=False, shift=False, double_click=False, ripple=False,
                       alt=False, typed=""):
    """Press the key at `frame` in timeline row `row` (an index into timeline_row_details(as_shown=True)) as the
    mouse does: a click picks it (Shift adds, Ctrl takes away, double_click picks the row's every key); dragged to
    `to_frame`, or with frames `typed` ("-3"), the selected keys move (Ctrl held while dragging, ripple: Ripple;
    alt: just the one channel). Returns False when the row has no key there."""
    return _oanim.timeline_key_press(int(row), int(frame), int(frame if to_frame is None else to_frame), bool(ctrl),
                                     bool(shift), bool(double_click), bool(ripple), bool(alt), str(typed))


def timeline_scrollbar_drag(start, end, part, frames):
    """The timeline's scroll bar dragged `frames` with the view at start..end: part "BAR" pans, "LEFT" or "RIGHT"
    (its ends) zoom that side, never closer than 10 frames. Returns the new (start, end)."""
    parts = {"BAR": 0, "LEFT": 1, "RIGHT": 2}
    return tuple(_oanim.timeline_scrollbar_drag(float(start), float(end), parts[part], float(frames)))


def timeline_hidden():
    """How many channels' rows the timeline's filters (anim.timeline_filter) take away: its red "N hidden"."""
    return _oanim.timeline_hidden()


def timeline_row_fold(row, open):
    """Fold (open=False) or open the timeline's row `row` (as timeline_row_details(as_shown=True) lists them) as
    its arrow does: a row holding the pick (holds_pick) stays folded only while the pick lasts. Folding is a view:
    it changes no keys. False when the row doesn't fold (a chained row never opens)."""
    return _oanim.timeline_row_fold(int(row), bool(open))


def timeline_row_chain(row):
    """Click the chain of the timeline's row `row` (as timeline_row_details(as_shown=True) lists them): a Drawing row
    keying the whole drawing (chain "DRAWING") turns Key Whole Drawing off, as an undo step. False when the row has no
    chain."""
    return _oanim.timeline_row_chain(int(row))


def timeline_row_path_show(row):
    """Click the name of the timeline's row `row` for its path: a bone's or point's row shows that path (a bone's
    Transform row its head's, its other rows its tip's), one path being shown at a time (doc.path_show_all off).
    False when there is no such row."""
    return _oanim.timeline_row_path_show(int(row))


def timeline_clear_question():
    """What Clear Timeline (the timeline's right-click menu off any key) asks before it deletes: "Delete all N keys on
    Mainline?", or on the action being edited."""
    return _oanim.timeline_clear_question()


def timeline_paste_question():
    """What Paste Timeline asks before it replaces the keys of the timeline being edited: "Replace all N keys on
    <it> with the M keys copied from <the copied timeline>?"."""
    return _oanim.timeline_paste_question()


def action_menu_rows(filter=""):
    """The timeline's action menu, top to bottom, as dicts: "tab" (-1 Mainline above the tabs, 0 Actions, 1 Bone
    actions), "rig" (the bone layer's id) and "rig_heading" (its name when it isn't the first listed), "group" (the
    bone's name, or "Fixes") and "group_kind" (1 a bone, 2 a 2 Axis Controller, 3 the fixes), "name" ("" for a New
    row, "add" True), "arrow" ("RIGHT", "LEFT", "UP", "DOWN" or None:
    a side, or the way a turn goes, LEFT counterclockwise), "full_turn" and "strength" (a fix's, else None). Only
    rows whose name or bone's name has `filter` in it, any case."""
    return _oanim.action_menu_rows(filter)


def action_menu_tab():
    """The tab the action menu opens on: 0 Actions or 1 Bone actions (the edited action's, on the mainline the last
    used)."""
    return _oanim.action_menu_tab()


def timeline_row_details(as_shown=False):
    """The timeline's rows as dicts: depth, name, red, pinned, changed, layer (a layer's own row: its id,
    else 0), fold (a folding row's key: set_ui_open("Timeline/" + fold, open) folds it), open, summary, label (as
    shown: "Summary / <name>" when a lone layer's row is the Summary too),
    holds_pick (a folding row holding the picked points or bones: open while the pick lasts, unless
    folded since), frames (where it shows keys),
    teal ((start, end) of the selected stretch where it is shaded on this row, the active one where several are, else
    None), teal_spans (every picked stretch shaded on it: (start, end, active)), chain ("DRAWING" on a
    Drawing row keying the whole drawing, else ""; a chained row never opens),
    hollow_frames (frames drawn hollow: other channels have keys there but the picked bones and points don't),
    waves (its bent stretches' waves: (first key's frame, last key's, "PLAIN" grey, "KEYS" both keys picked or
    "STRETCH" on a picked stretch of the path)) and stretch_pickable (Alt click picks a stretch: a chained row or a single channel's). as_shown=True lists them
    folded as the project keeps them (else every row open but chained ones)."""
    return [dict(r) for r in _oanim.timeline_rows(bool(as_shown))]


def timeline_double_click_keys(double_click, alt=False):
    """Test hook: whether a press between keys in a timeline row keys its channels there (a double-click does, but
    not with Alt held: two quick Alt clicks are two stretch picks)."""
    return _oanim.timeline_double_click_keys(bool(double_click), bool(alt))


def timeline_row_alt_click(row, frame, shift=False):
    """Alt click (Shift Alt with shift=True) on `frame` of timeline row `row` (an index into
    timeline_row_details(as_shown=True)): anim.timeline_stretch_pick on the row's channels. False when it did
    nothing."""
    return _oanim.timeline_row_alt_click(int(row), int(frame), bool(shift))


def undo_history():
    """(step names, index of the active step)."""
    return _oanim.undo_history()


def undo_frames():
    """The frame undoing or redoing each of undo_history's steps goes to, to show what it changes: None for a step
    that changes nothing belonging to a frame (a rename, a setting, what is selected), which leaves the frame as it
    is."""
    return [frame for frame, mode in _oanim.undo_frames()]


def undo_edit_modes():
    """The mode (as edit_mode gives it) undoing or redoing each of undo_history's steps switches to: None for a step
    undo_frames gives no frame for."""
    return [mode or None for frame, mode in _oanim.undo_frames()]


def banner_report():
    """The report the status bar shows, as (how many have been shown, type ("INFO", "WARNING" or
    "ERROR"), title, message, hint): a test compares the count before and after to see whether an
    action reported something."""
    return _oanim.banner_report()


def report(message, type="INFO"):
    """Show a message in the Info editor. type is "INFO", "WARNING" or "ERROR"."""
    _oanim.report(type, message)


def clipboard_set_image(rgba, width, height):
    """Put an image on the system clipboard (as the Render Result's Copy Image does): `rgba` is bytes,
    width * height * 4 of them, rows from the top. It goes as a PNG (keeping transparency) and a bitmap."""
    _oanim.clipboard_set_image(bytes(rgba), int(width), int(height))


def switch_link_report(switch):
    """Open the Link Report for a linked switch (its group's names by switch). False when it isn't linked."""
    return _oanim.switch_link_report(switch.id if hasattr(switch, "id") else int(switch))


def bone_turn_snap(degrees, rotate_key=True):
    """For tests: where Ctrl puts a turn of `degrees` of the active bone layer's picked bones, as R has it
    (`rotate_key`: the bone's direction) or the Transform Bones tool's turn (its box's): (degrees, what it snapped
    to: "45°", "start" or "setup")."""
    return tuple(_oanim.bone_turn_snap(float(degrees), bool(rotate_key)))


def frame_sync_playing(frame, edits):
    """Go to `frame` as playing does in the main loop (for tests): `edits` stands for the stamp of edits the app
    can see coming (Python runs, undo steps, operators, UI edits). While it stays the same, drawings switches hide
    that come out the same on every frame are neither recorded nor evaluated."""
    _oanim.frame_sync_playing(int(frame), int(edits))


def switch_preview(switch=None, child=None):
    """Preview a switch's child in the viewport, as hovering a tile on the asset shelf does: shown in
    place of the pick, nothing keyed, no undo step; renders keep the pick. Without arguments it ends."""
    if switch is None:
        _oanim.switch_preview(0, 0)
    else:
        _oanim.switch_preview(switch.id if hasattr(switch, "id") else int(switch),
                              0 if child is None else (child.id if hasattr(child, "id") else int(child)))


def render_png(filepath, width=0, height=0, guides=False, transparent=None):
    """Render the current frame through the camera to a PNG, as Render Frame does: `width` x `height`
    (0: the document's size), with guide layers (a reference) too if `guides`, and a clear background if
    `transparent` (None: the document's Transparent, document.render_transparent; always clear with guides). The window renders it on its next frame, so the file appears just after this returns
    (wait for it). The camera's frame fills the picture: a document point shows at pixel
    (w/2 + s*fx, h/2 - s*fy), s = h/2, where (fx, fy) = oanim.data.camera.to_frame(point)."""
    _oanim.render_png(str(filepath), int(width), int(height), bool(guides),
                      _oanim.context().document.render_transparent if transparent is None else bool(transparent))


def render_animation_status():
    """How oanim.ops.render.render_animation is getting on: {"running", "done", "total", "saved", "error"} (`saved`: the
    video, or the first PNG, once it has finished)."""
    return _oanim.render_animation_status()


def render_animation_cancel():
    """Stop the animation being rendered: a video isn't kept, PNGs already saved are."""
    _oanim.render_animation_cancel()


def cursor():
    """The 2D cursor's place (document space), as Shift S and the Cursor tool set it."""
    return tuple(_oanim.cursor_get())


def set_cursor(position):
    """Put the 2D cursor at `position` (x, y), document space."""
    _oanim.cursor_set(float(position[0]), float(position[1]))


def snapping():
    """Snap, the viewport header's magnet: {"on", "points", "pen_join"}. On, a moved point (G) lands on another point
    near it (points, the only target for now) and Ctrl frees it; off, Ctrl snaps. pen_join is the Bezier Pen's own Join
    Points, apart from Snap."""
    return dict(_oanim.snapping())


def set_snapping(on=None, points=None, pen_join=None):
    """Set Snap and what it lands on (None leaves a setting as it is); saved with the file but pen_join."""
    _oanim.set_snapping(on, points, pen_join)


def mirror_editing():
    """Whether Mirror X (the viewport header's butterfly) is on for the active layer (`layer.mirror_x`)."""
    return bool(_oanim.mirror_editing())


def set_mirror_editing(x=False):
    """Turn Mirror X on or off for every layer: edits and drawing also apply to their mirror image across the layer's
    vertical axis. `layer.mirror_x` is one layer's."""
    _oanim.set_mirror_editing(bool(x))
