/* The interface's named colours (ui_colors.hh): each its name, what it colours, and its default in a dark and a light
 * theme, as a rule (ui/color_rules.hh): one of the theme's main colours by name ({main.text}, {main.area}, ...),
 * another named colour, a share of the way between two in OKLab (mix), lighter or darker (lightness), or a colour of
 * its own. High contrast themes take their side's. Add a colour by adding a line: the enum, the list, Python and
 * Preferences' All Colours all follow. */

UI_COLOR(Text, "text",
         "Text drawn by hand: names in lists, labels on canvases and graphs.",
         "{main.text}", "{main.text}")
UI_COLOR(TextBright, "text.bright",
         "Text and icons that brighten under the pointer.",
         "lightness({main.text}, +7.4%)", "lightness({main.text}, -12%)")
UI_COLOR(TextSoft, "text.soft",
         "Quieter text, like the timeline ruler's frame numbers.",
         "mix({main.greyed}, {main.text}, 15.7%)", "mix({main.greyed}, {main.text}, 15.4%)")
UI_COLOR(TextOff, "text.off",
         "Greyed text and marks: what is off or can't be used.",
         "{main.greyed}", "{main.greyed}")
UI_COLOR(TextDark, "text.dark",
         "Text on a light colour, like a switch key's name.",
         "{main.bar}", "{main.bar}")
UI_COLOR(LineNumber, "line_number",
         "Line numbers in the Text Editor.",
         "mix({main.button}, {main.greyed}, 62.7%)", "mix({main.button}, {main.greyed}, 61.4%)")
UI_COLOR(LineNumberCurrent, "line_number.current",
         "The line number of the line the cursor is on.",
         "{main.text}", "{main.text}")
UI_COLOR(Icon, "icon",
         "Every icon, unless a surface's Icon is changed.",
         "{main.text}", "#E6E6E6")
UI_COLOR(Grip, "grip",
         "Grip dots of a list that can be resized.",
         "mix({main.button}, {main.greyed}, 78.5%)", "mix({main.button}, {main.greyed}, 78.5%)")
UI_COLOR(GripHover, "grip.hover",
         "Grip dots under the pointer.",
         "mix({main.greyed}, {main.text}, 75.9%)", "mix({main.greyed}, {main.text}, 73.8%)")
UI_COLOR(ShelfInk, "shelf.ink",
         "Dark drawing on the brush shelves' light tiles.",
         "mix({main.bar}, {main.area}, 5.2%)", "mix({main.bar}, {main.area}, 5.2%)")
UI_COLOR(ShelfInkFaint, "shelf.ink_faint",
         "Faint strokes on the brush shelves' tiles.",
         "mix({main.greyed}, {main.text}, 31.6%)", "mix({main.greyed}, {main.text}, 29.4%)")
UI_COLOR(TreeLine, "tree_line",
         "The lines joining a layer to the group it is in.",
         "mix({main.button}, {main.greyed}, 32.3%)", "mix({main.button}, {main.greyed}, 31.6%)")
UI_COLOR(ViewportBack, "viewport.back",
         "Around the canvas in the viewport.",
         "{main.panel}", "{main.panel}")
UI_COLOR(ViewportHeader, "viewport.header",
         "The viewport's header bar, drawn over the canvas.",
         "{main.area}", "{main.area}")
UI_COLOR(BoxBack, "box.back",
         "Boxes inside a panel (a modifier's, a popover's).",
         "{main.panel}", "{main.panel}")
UI_COLOR(BoxOutline, "box.outline",
         "The outline of a box drawn over the canvas.",
         "{main.panel}", "{main.panel}")
UI_COLOR(BoxOutlineDark, "box.outline_dark",
         "Dark outlines round lists, menus drawn by hand and tool boxes.",
         "lightness({main.gap}, +5.9%)", "lightness({main.gap}, +4.4%)")
UI_COLOR(BoxInset, "box.inset",
         "The outline of a sunken box: a list of spots, a clip's edge.",
         "mix({main.bar}, {main.area}, 15.7%)", "mix({main.bar}, {main.area}, 15.7%)")
UI_COLOR(BoxEdge, "box.edge",
         "Thin edges inside a panel: a number field's inside, a settings box.",
         "mix({main.bar}, {main.area}, 68.4%)", "mix({main.bar}, {main.area}, 68.4%)")
UI_COLOR(ThumbBack, "thumb.back",
         "Behind thumbnails and swatches.",
         "{main.area}", "{main.area}")
UI_COLOR(ListBack, "list.back",
         "Behind the rows of a list.",
         "lightness({main.area}, -3.1%)", "lightness({main.area}, -2.4%)")
UI_COLOR(ListRowAlt, "list.row_alt",
         "Every other row of a list, a shade lighter.",
         "lightness({main.area}, -1.9%)", "lightness({main.area}, -1.4%)")
UI_COLOR(ListRowHover, "list.row_hover",
         "A list row under the pointer.",
         "mix({list.back}, {state.layer}, {strength.hover})", "mix({list.back}, {state.layer}, {strength.hover})")
UI_COLOR(ListRowPicked, "list.row_picked",
         "A row picked in a list of spots or actions.",
         "mix({main.area}, {main.panel}, 92.3%)", "mix({main.area}, {main.panel}, 92.3%)")
UI_COLOR(ListRowSpot, "list.row_spot",
         "A row in a controller's list of spots.",
         "mix({main.bar}, {main.area}, 94.7%)", "mix({main.bar}, {main.area}, 94.7%)")
UI_COLOR(ListDrop, "list.drop",
         "Where a row dragged in a list will land.",
         "readable({accent.fill}, on {list.back}, 3)", "readable({accent.fill}, on {list.back}, 3)")
UI_COLOR(ListDropText, "list.drop_text",
         "Words beside a dragged row: where it lands in a group.",
         "readable({accent.fill}, on {popup}, 4.5)", "readable({accent.fill}, on {popup}, 4.5)")
UI_COLOR(ListDropLeaves, "list.drop_leaves",
         "Words beside a dragged row that will leave its group.",
         "{meaning.highlight.text}", "{meaning.highlight.text}")
UI_COLOR(ListRemove, "list.remove",
         "The square behind a list row's x button.",
         "#4A4A52", "#4A4A52")
UI_COLOR(FieldDark, "field.dark",
         "Dark fields in a search box and the options beside it.",
         "lightness({main.area}, -3.1%)", "lightness({main.area}, -2.4%)")
UI_COLOR(FieldDarkHover, "field.dark_hover",
         "A dark field under the pointer.",
         "mix({field.dark}, {state.layer}, {strength.hover})", "mix({field.dark}, {state.layer}, {strength.hover})")
UI_COLOR(FieldDarkPressed, "field.dark_pressed",
         "A dark field while pressed.",
         "lightness({main.field}, +2%)", "lightness({main.field}, +1.4%)")
UI_COLOR(FieldPickerHover, "field.picker_hover",
         "A dropdown drawn by hand under the pointer.",
         "mix({main.area}, {state.layer}, {strength.hover})", "mix({main.area}, {state.layer}, {strength.hover})")
UI_COLOR(Popup, "popup",
         "Menus and pop-ups drawn by hand.",
         "{main.popup}", "{main.popup}")
UI_COLOR(MenuBar, "menu_bar",
         "The menu bar at the top of the window.",
         "{main.popup}", "{main.popup}")
UI_COLOR(LabelBack, "label.back",
         "The dark patch behind text over the canvas.",
         "{main.popup}", "{main.popup}")
UI_COLOR(ConsoleBack, "console.back",
         "Behind the Python Console's text.",
         "{main.bar}", "{main.bar}")
UI_COLOR(TextEditorBack, "text_editor.back",
         "Behind the Text Editor's text.",
         "mix({main.bar}, {main.area}, 31.5%)", "mix({main.bar}, {main.area}, 31.5%)")
UI_COLOR(TextEditorGutter, "text_editor.gutter",
         "The Text Editor's line number column.",
         "{main.bar}", "{main.bar}")
UI_COLOR(TabStrip, "tab_strip",
         "The strip down the side of Properties that holds its tabs.",
         "{main.bar}", "{main.bar}")
UI_COLOR(TabStripTab, "tab_strip.tab",
         "A tab in that strip, not picked.",
         "lightness({main.area}, -1.9%)", "lightness({main.area}, -1.4%)")
UI_COLOR(TabStripLine, "tab_strip.line",
         "The line between the tab strip and the panels.",
         "mix({main.bar}, {main.area}, 10.5%)", "mix({main.bar}, {main.area}, 10.5%)")
UI_COLOR(WindowTab, "window_tab",
         "A window's tab that isn't the one in front.",
         "mix({main.bar}, {main.area}, 47.3%)", "mix({main.bar}, {main.area}, 47.3%)")
UI_COLOR(WindowTabActive, "window_tab.active",
         "The window's tab in front.",
         "{main.area}", "{main.area}")
UI_COLOR(WindowTabEdge, "window_tab.edge",
         "The edge under the window's tabs.",
         "{main.panel}", "{main.panel}")
UI_COLOR(ScrollTrack, "scroll.track",
         "The track of a scroll bar drawn by hand.",
         "lightness({main.field}, +2%)", "lightness({main.field}, +1.4%)")
UI_COLOR(ScrollTrackDark, "scroll.track_dark",
         "The track of the timeline's zoom bar.",
         "mix({main.gap}, {main.bar}, 85.7%)", "mix({main.gap}, {main.bar}, 85.7%)")
UI_COLOR(ScrollThumb, "scroll.thumb",
         "The handle of the timeline's zoom bar.",
         "mix({main.button}, {main.greyed}, 21.4%)", "mix({main.button}, {main.greyed}, 20.8%)")
UI_COLOR(ShelfBack, "shelf.back",
         "Behind a shelf of tool or brush tiles.",
         "lightness({main.area}, -1.9%)", "lightness({main.area}, -1.4%)")
UI_COLOR(ShelfHeader, "shelf.header",
         "A shelf's header.",
         "mix({main.bar}, {main.area}, 31.5%)", "mix({main.bar}, {main.area}, 31.5%)")
UI_COLOR(ShelfLine, "shelf.line",
         "The line along the top of a shelf.",
         "{main.popup}", "{main.popup}")
UI_COLOR(ShelfButton, "shelf.button",
         "A shelf's add button.",
         "mix({main.area}, {main.panel}, 76.9%)", "mix({main.area}, {main.panel}, 76.9%)")
UI_COLOR(ShelfButtonHover, "shelf.button_hover",
         "A shelf's add button under the pointer.",
         "mix({shelf.button}, {state.layer}, {strength.hover})", "mix({shelf.button}, {state.layer}, {strength.hover})")
UI_COLOR(ShelfButtonOutline, "shelf.button_outline",
         "The outline of a shelf's add button.",
         "mix({main.button}, {main.greyed}, 21.4%)", "mix({main.button}, {main.greyed}, 20.8%)")
UI_COLOR(ToolbarTile, "toolbar.tile",
         "A tool's tile on the toolbar.",
         "lightness({main.area}, -3.1%)", "lightness({main.area}, -2.4%)")
UI_COLOR(ToolbarTileHover, "toolbar.tile_hover",
         "A tool's tile under the pointer.",
         "mix({toolbar.tile}, {state.layer}, {strength.hover})", "mix({toolbar.tile}, {state.layer}, {strength.hover})")
UI_COLOR(ToolbarTileOutline, "toolbar.tile_outline",
         "The outline round each tool's tile.",
         "{main.panel}", "{main.panel}")
UI_COLOR(AccentToolbarFill, "accent.toolbar.fill",
         "The picked tool's tile in the toolbar.",
         "{accent.fill}", "{accent.fill}")
UI_COLOR(AccentListsFill, "accent.lists.fill",
         "The active row in lists (Layers editor, timeline).",
         "mix({accent.fill}, #000000, 21.6%)", "mix({accent.fill}, #000000, 21.6%)")
UI_COLOR(AccentListsPicked, "accent.lists.picked",
         "The other picked rows in a list, darker than the active one.",
         "mix({accent.fill}, #000000, 44%)", "mix({accent.fill}, #000000, 44%)")
UI_COLOR(AccentListsOn, "accent.lists.on",
         "Text and icons on a picked row in lists.",
         "readable({text.on_accent}, on {accent.lists.fill}, 4.5)",
         "readable({text.on_accent}, on {accent.lists.fill}, 4.5)")
UI_COLOR(AccentListsPickedOn, "accent.lists.picked_on",
         "Names on picked rows other than the active one.",
         "readable({accent.lists.on}, on {accent.lists.picked}, 4.5)",
         "readable({accent.lists.on}, on {accent.lists.picked}, 4.5)")
UI_COLOR(AccentButtonsFill, "accent.buttons.fill",
         "Switched-on or pressed buttons, toggles and ticked boxes.",
         "{accent.fill}", "{accent.fill}")
UI_COLOR(AccentButtonsOn, "accent.buttons.on",
         "Text and icons on a switched-on button.",
         "readable({text.on_accent}, on {accent.buttons.fill}, 4.5)",
         "readable({text.on_accent}, on {accent.buttons.fill}, 4.5)")
UI_COLOR(AccentSlidersOn, "accent.sliders.on",
         "Sliders' On Accent: what a slider's filled part is pressed toward.",
         "{text.on_accent}", "{text.on_accent}")
UI_COLOR(AccentTabsFill, "accent.tabs.fill",
         "The picked tab (Switches, Poses, Actions, Brush Settings).",
         "{accent.fill}", "{accent.fill}")
UI_COLOR(AccentTabsOn, "accent.tabs.on",
         "The picked tab's words and icon.",
         "readable({text.on_accent}, on {accent.tabs.fill}, 4.5)",
         "readable({text.on_accent}, on {accent.tabs.fill}, 4.5)")
UI_COLOR(StateLayer, "state.layer",
         "Laid over things under the pointer, pressed or dragged.",
         "{main.text}", "#FFFFFF")
UI_COLOR(ToolbarTilePickedHover, "toolbar.tile_picked_hover",
         "A switch on the toolbar under the pointer.",
         "{panel.hover}", "{panel.hover}")
UI_COLOR(ToolbarPopup, "toolbar.popup",
         "The toolbar's pop-up of more tools.",
         "{main.popup}", "{main.popup}")
UI_COLOR(ToolbarPopupOutline, "toolbar.popup_outline",
         "Its outline.",
         "lightness({main.gap}, +5.9%)", "lightness({main.gap}, +4.4%)")
UI_COLOR(NavigationInner, "navigation.inner",
         "The navigation buttons' insides.",
         "{main.popup}", "{main.popup}")
UI_COLOR(NavigationInnerHover, "navigation.inner_hover",
         "A navigation button under the pointer.",
         "{main.button}", "{main.button}")
UI_COLOR(NavigationOutline, "navigation.outline",
         "The navigation buttons' outlines.",
         "lightness({main.gap}, +5.9%)", "lightness({main.gap}, +4.4%)")
UI_COLOR(TimelineRegion, "timeline.region",
         "The timeline's side region.",
         "lightness({main.area}, -1.9%)", "lightness({main.area}, -1.4%)")
UI_COLOR(TimelineGrid, "timeline.grid",
         "The timeline's lines at each labelled frame.",
         "mix({main.area}, {main.panel}, 76.9%)", "mix({main.area}, {main.panel}, 76.9%)")
UI_COLOR(TimelineGridMinor, "timeline.grid_minor",
         "The timeline's lines between them.",
         "mix({main.area}, {main.panel}, 7.6%)", "mix({main.area}, {main.panel}, 7.6%)")
UI_COLOR(TimelineRowLine, "timeline.row_line",
         "The line under each timeline row.",
         "lightness({main.field}, +2%)", "lightness({main.field}, +1.4%)")
UI_COLOR(TimelineRowBack, "timeline.row_back",
         "A layer's row in the timeline's list of channels.",
         "mix({main.area}, {main.panel}, 76.9%)", "mix({main.area}, {main.panel}, 76.9%)")
UI_COLOR(TimelineChannels, "timeline.channels",
         "Behind the timeline's list of channels.",
         "mix({main.bar}, {main.area}, 47.3%)", "mix({main.bar}, {main.area}, 47.3%)")
UI_COLOR(TimelineChannelsEdge, "timeline.channels_edge",
         "The line between the list of channels and the keys.",
         "{main.popup}", "{main.popup}")
UI_COLOR(TimelineKeyHole, "timeline.key_hole",
         "The hole in a key only some of a row's channels have.",
         "lightness({main.area}, -1.9%)", "lightness({main.area}, -1.4%)")
UI_COLOR(TimelineSwitchKey, "timeline.switch_key",
         "A switch key's bar.",
         "mix({main.panel}, {main.button}, 56.5%)", "mix({main.panel}, {main.button}, 56.5%)")
UI_COLOR(TimelineClipHandle, "timeline.clip_handle",
         "A media clip's handles.",
         "lightness({main.field}, +2%)", "lightness({main.field}, +1.4%)")
UI_COLOR(TimelineClipEdge, "timeline.clip_edge",
         "A media clip's outline.",
         "mix({main.bar}, {main.area}, 15.7%)", "mix({main.bar}, {main.area}, 15.7%)")
UI_COLOR(GraphBack, "graph.back",
         "Behind a graph or curve (timing, taper, a key's curve).",
         "{main.bar}", "{main.bar}")
UI_COLOR(GraphLine, "graph.line",
         "A graph's middle line.",
         "mix({main.panel}, {main.button}, 30.4%)", "mix({main.panel}, {main.button}, 30.4%)")
UI_COLOR(GraphGrid, "graph.grid",
         "A graph's lines at each frame.",
         "mix({main.bar}, {main.area}, 68.4%)", "mix({main.bar}, {main.area}, 68.4%)")
UI_COLOR(GraphAxis, "graph.axis",
         "A graph's lines at 0 and 1.",
         "mix({main.button}, {main.greyed}, 21.4%)", "mix({main.button}, {main.greyed}, 20.8%)")
UI_COLOR(GraphDotOutline, "graph.dot_outline",
         "The dark rim round a graph's dots.",
         "lightness({main.gap}, -0.7%)", "lightness({main.gap}, +0.5%)")
UI_COLOR(PathTimingBack, "path_timing.back",
         "Behind the Path Timing editor.",
         "lightness({main.gap}, +5.9%)", "lightness({main.gap}, +4.4%)")
UI_COLOR(PathTimingKeys, "path_timing.keys",
         "Behind its column of keys.",
         "mix({main.bar}, {main.area}, 47.3%)", "mix({main.bar}, {main.area}, 47.3%)")
UI_COLOR(PathTimingEdge, "path_timing.edge",
         "The line along its top.",
         "{main.popup}", "{main.popup}")
UI_COLOR(PathTimingRule, "path_timing.rule",
         "The line under a heading in it.",
         "mix({main.panel}, {main.button}, 47.8%)", "mix({main.panel}, {main.button}, 47.8%)")
UI_COLOR(AccentFill, "accent.fill",
         "Behind things picked or switched on.",
         "{main.accent}", "{main.accent}")
UI_COLOR(AccentFillHover, "accent.fill_hover",
         "A picked or switched-on thing under the pointer.",
         "mix({accent.fill}, {text.on_accent}, {strength.picked_hover})", "mix({accent.fill}, {text.on_accent}, {strength.picked_hover})")
UI_COLOR(AccentSlidersFill, "accent.sliders.fill",
         "The filled part of a slider or number field.",
         "{accent.fill}", "{accent.fill}")
UI_COLOR(Focus, "focus",
         "The outline round what the keyboard is on.",
         "{main.accent}", "{main.accent}")
UI_COLOR(Playhead, "playhead",
         "The current frame's line.",
         "{main.accent}", "{main.accent}")
UI_COLOR(Strength, "strength",
         "The circle showing a brush's strength while it is dragged.",
         "{main.accent}", "{main.accent}")
UI_COLOR(UnpickedTab, "unpicked.tab",
         "A tab under the pointer that isn't picked.",
         "{panel.hover}", "{panel.hover}")
UI_COLOR(ButtonHoverLit, "button.hover_lit",
         "A key's curve button with no keys under it.",
         "{main.button}", "{main.button}")
UI_COLOR(LayerVector, "layer.vector",
         "Vector layers' and data's icons.",
         "{main.vector}", "{main.vector}")
UI_COLOR(LayerRaster, "layer.raster",
         "Raster and media layers' icons.",
         "{main.raster}", "{main.raster}")
UI_COLOR(LayerBone, "layer.bone",
         "Bone layers' icons.",
         "{main.bone}", "{main.bone}")
UI_COLOR(LayerAccent, "layer.accent",
         "What belongs to every layer: the Layer tab, references.",
         "{main.layer}", "{main.layer}")
UI_COLOR(CameraLine, "camera.line",
         "The camera's frame in the viewport, not picked.",
         "{main.bar}", "{main.bar}")
UI_COLOR(CameraTextOnLight, "camera.text_on_light",
         "The camera's name over a light background.",
         "{main.area}", "{main.area}")
UI_COLOR(LimitEnd, "limit.end",
         "The rim round a Limit Angle arc's ends.",
         "{main.bar}", "{main.bar}")
UI_COLOR(SharedMarkEdge, "shared_mark.edge",
         "The rim round the corner mark on a value several things share.",
         "{main.area}", "{main.area}")
UI_COLOR(Border, "border",
         "Lines between things: borders of pop-ups, separators, table lines.",
         "lightness({main.gap}, +5.9%)", "lightness({main.gap}, +4.4%)")
UI_COLOR(ButtonHover, "button.hover",
         "A button, field or scroll bar under the pointer.",
         "mix({main.button}, {state.layer}, {strength.hover})", "mix({main.button}, {state.layer}, {strength.hover})")
UI_COLOR(ButtonPressed, "button.pressed",
         "A pressed button, and a picked header row.",
         "{accent.buttons.fill}", "{accent.buttons.fill}")
UI_COLOR(FieldPressed, "field.pressed",
         "A field while it is being typed in or dragged.",
         "lightness({main.field}, +2%)", "lightness({main.field}, +1.4%)")
UI_COLOR(ScrollbarPressed, "scrollbar.pressed",
         "A scroll bar's handle while dragged.",
         "mix({main.button}, {state.layer}, {strength.drag})", "mix({main.button}, {state.layer}, {strength.drag})")
UI_COLOR(PanelHover, "panel.hover",
         "A panel's header or a row under the pointer.",
         "mix({main.panel}, {state.layer}, {strength.hover})", "mix({main.panel}, {state.layer}, {strength.hover})")
UI_COLOR(SliderPressed, "slider.pressed",
         "A slider's handle while dragged.",
         "mix({accent.sliders.fill}, {accent.sliders.on}, {strength.press})", "mix({accent.sliders.fill}, {accent.sliders.on}, {strength.press})")
UI_COLOR(CheckMark, "check_mark",
         "The mark in a ticked box.",
         "#FFFFFF", "{main.text}")
UI_COLOR(TextHidden, "text.hidden",
         "The name of a hidden layer or of something not in use.",
         "mix({main.button}, {main.greyed}, 78.5%)", "mix({main.button}, {main.greyed}, 78.5%)")
UI_COLOR(TextMissing, "text.missing",
         "A name whose thing is missing, and counts beside names.",
         "mix({main.greyed}, {main.text}, 4.4%)", "mix({main.greyed}, {main.text}, 4.4%)")
UI_COLOR(TextPicked, "text.picked",
         "The name of the picked row in a list, on the Accent Color.",
         "lightness({main.text}, +7.4%)", "#FFFFFF")
UI_COLOR(TextOnAccent, "text.on_accent",
         "A layer's name on its Accent Color row (timeline, Layers editor).",
         "{main.text}", "#FFFFFF")
UI_COLOR(WindowTabTextActive, "window_tab.text_active",
         "A window tab's text in front or under the pointer.",
         "lightness({main.text}, +7.4%)", "lightness({main.text}, -12%)")
UI_COLOR(TextDim, "text.dim",
         "A value of a setting that is switched off.",
         "mix({main.button}, {main.greyed}, 50.3%)", "mix({main.button}, {main.greyed}, 49.2%)")
UI_COLOR(LabelQuiet, "label.quiet",
         "Quieter row labels (the Shape panel's, under Material).",
         "mix({main.greyed}, {main.text}, 45%)", "mix({main.greyed}, {main.text}, 45%)")
UI_COLOR(TextNote, "text.note",
         "Notes beside a value (the last operation's), quiet marks in lists.",
         "mix({main.greyed}, {main.text}, 15.7%)", "mix({main.greyed}, {main.text}, 15.4%)")
UI_COLOR(TextPath, "text.path",
         "The parts of a path or name in a breadcrumb, a row's name not active.",
         "mix({main.greyed}, {main.text}, 45.1%)", "mix({main.greyed}, {main.text}, 42.5%)")
UI_COLOR(TextPathGap, "text.path_gap",
         "The marks between those parts.",
         "mix({main.button}, {main.greyed}, 78.5%)", "mix({main.button}, {main.greyed}, 78.5%)")
UI_COLOR(WindowTabText, "window_tab.text",
         "A window tab's text when it isn't in front.",
         "mix({main.greyed}, {main.text}, 44%)", "mix({main.greyed}, {main.text}, 41.3%)")
UI_COLOR(IconRowHover, "icon.row_hover",
         "An icon on a list row under the pointer.",
         "lightness({main.text}, +7.4%)", "lightness({main.text}, -12%)")
UI_COLOR(IconRowLinked, "icon.row_linked",
         "An eye or link on a row that follows another.",
         "mix({main.button}, {main.greyed}, 39.5%)", "mix({main.button}, {main.greyed}, 38.1%)")
UI_COLOR(IconRowDim, "icon.row_dim",
         "Quiet icons on rows: paint marks, grips.",
         "mix({main.greyed}, {main.text}, 4.4%)", "mix({main.greyed}, {main.text}, 4.4%)")
UI_COLOR(ListRowGlow, "list.row_glow",
         "The light laid over a list row under the pointer (at a low strength).",
         "lightness({main.text}, +7.4%)", "lightness({main.text}, -12%)")
UI_COLOR(Card, "card",
         "A card in the Brush Settings window.",
         "mix({main.bar}, {main.area}, 89.4%)", "mix({main.bar}, {main.area}, 89.4%)")
UI_COLOR(CardHover, "card.hover",
         "A card under the pointer.",
         "mix({card}, {state.layer}, {strength.hover})", "mix({card}, {state.layer}, {strength.hover})")
UI_COLOR(CardWell, "card.well",
         "The well cards sit in.",
         "mix({main.bar}, {main.area}, 47.3%)", "mix({main.bar}, {main.area}, 47.3%)")
UI_COLOR(GraphGridMinor, "graph.grid_minor",
         "A graph's fine lines.",
         "mix({main.area}, {main.panel}, 23%)", "mix({main.area}, {main.panel}, 23%)")
UI_COLOR(GraphGridMajor, "graph.grid_major",
         "A graph's lines at the quarters.",
         "mix({main.panel}, {main.button}, 56.5%)", "mix({main.panel}, {main.button}, 56.5%)")
UI_COLOR(GraphGridMiddle, "graph.grid_middle",
         "A graph's middle line.",
         "mix({main.button}, {main.greyed}, 1.7%)", "mix({main.button}, {main.greyed}, 1.7%)")
UI_COLOR(GraphFrame, "graph.frame",
         "A graph's outline.",
         "mix({main.panel}, {main.button}, 82.6%)", "mix({main.panel}, {main.button}, 82.6%)")
UI_COLOR(TimelineKey, "timeline.key",
         "A key in the timeline.",
         "mix({main.greyed}, {main.text}, 90%)", "mix({main.greyed}, {main.text}, 89.7%)")
UI_COLOR(TimelineZoomGrip, "timeline.zoom_grip",
         "The ends of the timeline's zoom bar.",
         "mix({main.greyed}, {main.text}, 40.6%)", "mix({main.greyed}, {main.text}, 37.7%)")
UI_COLOR(SliderTrack, "slider.track",
         "A small slider's track (the Magic Wand's Tolerance).",
         "mix({main.area}, {main.panel}, 76.9%)", "mix({main.area}, {main.panel}, 76.9%)")
UI_COLOR(ContrastBorder, "contrast_border",
         "The line round buttons, fields and panels in high contrast themes.",
         "#6FC3DF", "#0F4A85")
UI_COLOR(ToolbarIconPicked, "toolbar.icon_picked",
         "The picked tool's icon on its tile.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(IconOnAccent, "icon.on_accent",
         "Layers editor icons on a picked layer's row.",
         "{list.icon.quiet}", "#FFFFFF")
UI_COLOR(IconHighlightOnAccent, "icon.highlight_on_accent",
         "The clip arrow and mask symbol on a picked row in the Layers editor.",
         "readable({meaning.highlight.line}, on {accent.lists.fill}, 3)",
         "readable({meaning.highlight.line}, on {accent.lists.fill}, 3)")
UI_COLOR(IconFaintOnAccent, "icon.faint_on_accent",
         "A hidden layer's eye on a picked row in the Layers editor.",
         "{list.icon.faint}", "mix({main.accent}, {main.field}, 45.4%)")
UI_COLOR(TextHiddenOnAccent, "text.hidden_on_accent",
         "A hidden layer's name on a picked row in the Layers editor.",
         "mix({accent.lists.picked_on}, {accent.lists.picked}, 45%)",
         "mix({accent.lists.picked_on}, {accent.lists.picked}, 45%)")
UI_COLOR(TextOffOnAccent, "text.off_on_accent",
         "Greyed text on the active row.",
         "mix({accent.lists.on}, {accent.lists.fill}, 45%)", "mix({accent.lists.on}, {accent.lists.fill}, 45%)")
UI_COLOR(TextOffOnPicked, "text.off_on_picked",
         "Greyed text on the other picked rows.",
         "mix({accent.lists.picked_on}, {accent.lists.picked}, 45%)",
         "mix({accent.lists.picked_on}, {accent.lists.picked}, 45%)")
UI_COLOR(TextNotice, "text.notice",
         "Orange notes that explain or sum something up.",
         "readable(#FFB86C, on {main.area}, 4.5)", "readable(#FFB86C, on {main.area}, 4.5)")
UI_COLOR(TextHint, "text.hint",
         "The greyed word in an empty search or name field.",
         "readable({text.off}, on {main.field}, 4.5)", "readable({text.off}, on {main.field}, 4.5)")
UI_COLOR(IconRim, "icon.rim",
         "The thin rim round icons hard to see (Icon Shadow).",
         "#000000", "#000000")

/* Every surface: what sits on its background, in tiers (each the text or icon colour a share of the way from the
 * background, by the theme's strengths) so quiet text is equally quiet everywhere. A light theme's icons are its
 * surface's text, but light on buttons, headers and the toolbar (Icon). */
#define UI_SURFACE_ROLES(Id, name, label, back, icon, icon_light)                                                          \
  UI_COLOR(Id##Text, name ".text", "Text on " label ".", "{text}", "{text}")                                       \
  UI_COLOR(Id##Quiet, name ".quiet", "Quieter text on " label ".",                                                  \
           "mix(" back ", {" name ".text}, {strength.quiet})", "mix(" back ", {" name ".text}, {strength.quiet})") \
  UI_COLOR(Id##Off, name ".off", "Text on " label " that can't be used now.",                                       \
           "mix(" back ", {" name ".text}, {strength.off})", "mix(" back ", {" name ".text}, {strength.off})")     \
  UI_COLOR(Id##Faint, name ".faint", "Hidden or switched-off text on " label ".",                                     \
           "mix(" back ", {" name ".text}, {strength.faint})", "mix(" back ", {" name ".text}, {strength.faint})") \
  UI_COLOR(Id##Icon, name ".icon", "Icons on " label ".", icon, icon_light)                                        \
  UI_COLOR(Id##IconQuiet, name ".icon.quiet", "Quieter icons on " label ".",                                       \
           "mix(" back ", {" name ".icon}, {strength.quiet})", "mix(" back ", {" name ".icon}, {strength.quiet})") \
  UI_COLOR(Id##IconOff, name ".icon.off", "Icons on " label " that can't be used now.",                            \
           "mix(" back ", {" name ".icon}, {strength.off})", "mix(" back ", {" name ".icon}, {strength.off})")    \
  UI_COLOR(Id##IconFaint, name ".icon.faint", "Icons of hidden or switched-off things on " label ".",              \
           "mix(" back ", {" name ".icon}, {strength.faint})", "mix(" back ", {" name ".icon}, {strength.faint})")   \
  UI_COLOR(Id##Accent, name ".accent", "Accent Mark on " label ": accent text, lines and ticks.",                         \
           "readable({main.accent}, on " back ", 3)", "readable({main.accent}, on " back ", 3)")
UI_SURFACE_ROLES(Area, "area", "an area's background", "{main.area}", "{icon}", "{area.text}")
UI_SURFACE_ROLES(Panel, "panel", "panels", "{main.panel}", "{icon}", "{panel.text}")
UI_SURFACE_ROLES(List, "list", "lists (the Layers editor, Properties' lists)", "{list.back}", "{icon}", "{list.text}")
UI_SURFACE_ROLES(Header, "header", "title and menu bars and headers", "{main.bar}", "{icon}", "{icon}")
UI_SURFACE_ROLES(Popup, "popup", "menus and pop-ups", "{main.popup}", "{icon}", "{popup.text}")
UI_SURFACE_ROLES(Tooltip, "tooltip", "tooltips", "{main.popup}", "{icon}", "{tooltip.text}")
UI_SURFACE_ROLES(Button, "button", "buttons and number fields", "{main.button}", "{icon}", "{icon}")
UI_SURFACE_ROLES(Field, "field", "text fields", "{main.field}", "{icon}", "{field.text}")
/* The toolbar's icons are pictures: Icon colours their white parts (white leaves them as drawn). */
UI_SURFACE_ROLES(Toolbar, "toolbar", "the toolbar's tiles", "{toolbar.tile}", "#FFFFFF", "#FFFFFF")
UI_SURFACE_ROLES(Timeline, "timeline", "the timeline", "{timeline.region}", "{icon}", "{timeline.text}")
UI_SURFACE_ROLES(ViewportHeader, "viewport_header", "the viewport's header", "{viewport.header}", "{icon}", "{icon}")
#undef UI_SURFACE_ROLES

/* Meaning colours: each meaning one base and a small scale from it, every step changeable. Colour-blind friendly
 * (ThemeColors::colour_blind) swaps the bases for ones told apart by lightness too (`COLOUR_BLIND` in ui_colors.cc). */
#define UI_MEANING(Id, name, label, uses, base)                                                                     \
  UI_COLOR(Meaning##Id, "meaning." name, label ": " uses ".", base, base)                                         \
  UI_COLOR(Meaning##Id##Fill, "meaning." name ".fill", label " as a solid fill or mark.", "{meaning." name "}",    \
           "{meaning." name "}")                                                                                   \
  UI_COLOR(Meaning##Id##FillHover, "meaning." name ".fill_hover", label "'s fill or mark under the pointer.",      \
           "mix({meaning." name ".fill}, #FFFFFF, 40%)", "mix({meaning." name ".fill}, #FFFFFF, 40%)")             \
  UI_COLOR(Meaning##Id##Subtle, "meaning." name ".subtle", label " as a faint tint behind a row or a card.",      \
           "alpha({meaning." name "}, 15%)", "alpha({meaning." name "}, 15%)")                                    \
  UI_COLOR(Meaning##Id##Line, "meaning." name ".line", label " as an outline or a line.", "{meaning." name "}",   \
           "{meaning." name "}")                                                                                   \
  UI_COLOR(Meaning##Id##Text, "meaning." name ".text", label " as words.",                                          \
           "readable({meaning." name "}, on {main.area}, 4.5)", "readable({meaning." name "}, on {main.area}, 4.5)")
UI_MEANING(Highlight, "highlight", "Highlight",
           "drop marks, drag targets, outlines saying here, peeked layers and masks", "#FF9A3C")
UI_MEANING(Warning, "warning", "Warning", "draw order rules and things that need a look", "#F0B040")
UI_MEANING(Error, "error", "Error", "missing or broken targets", "#E05050")
UI_MEANING(Info, "info", "Info", "references, linked things and shape handles", "#6FB8FF")
UI_MEANING(Good, "good", "Good", "on and working", "#52BE52")
UI_MEANING(Guide, "guide", "Guide", "guides and their render switch", "#86C4D6")
#undef UI_MEANING
/* Weight colours, a bone's pull from full to none (the weight tools' pictures); Colour-blind friendly swaps them too. */
UI_COLOR(WeightHot, "weight.hot", "Weight Hot: a point a bone pulls fully.", "#CA4646", "#CA4646")
UI_COLOR(WeightMid, "weight.mid", "Weight Mid: a point a bone pulls halfway.", "#52BE52", "#52BE52")
UI_COLOR(WeightCold, "weight.cold", "Weight Cold: a point a bone doesn't pull.", "#465ECA", "#465ECA")
/* The timeline's keys, bars and marks (named 2026-12-16; before, fixed in timeline.cc). */
UI_COLOR(TimelineKeyOutline, "timeline.key.outline",
         "The edge round every key and breakdown in the timeline.",
         "#000000C8", "#000000C8")
UI_COLOR(TimelineKeySelected, "timeline.key.selected",
         "A selected key.",
         "#FFBE33", "#FFBE33")
UI_COLOR(TimelineKeyBreakdown, "timeline.key.breakdown",
         "A breakdown key.",
         "#1F5FD6", "#1F5FD6")
UI_COLOR(TimelineKeyBreakdownSelected, "timeline.key.breakdown_selected",
         "A selected breakdown key.",
         "#8CC8FF", "#8CC8FF")
UI_COLOR(TimelineBentPath, "timeline.key.bent_path",
         "The wave between two keys whose motion path bends.",
         "#9A9AA0", "#6E6E74")
UI_COLOR(TimelineBentPathKeys, "timeline.key.bent_path_keys",
         "The bent path wave when both its keys are picked.",
         "{timeline.key.selected}", "{timeline.key.selected}")
UI_COLOR(TimelineBentPathPicked, "timeline.key.bent_path_picked",
         "The bent path wave on a picked stretch of a motion path.",
         "#C8FAFA", "#0E6A6A")
UI_COLOR(TimelinePathStretch, "timeline.path.stretch",
         "The shade on the active picked stretch of a motion path.",
         "#56DCDC50", "#56DCDC50")
UI_COLOR(TimelinePathStretchOther, "timeline.path.stretch_other",
         "The shade on the other picked stretches of a motion path.",
         "#2AB0B030", "#2AB0B030")
UI_COLOR(TimelineKeyHeaderPath, "timeline.key_header.path",
         "The key header's button while a motion path stretch is picked.",
         "#226E6E", "#226E6E")
UI_COLOR(TimelineKeyHeaderPathHover, "timeline.key_header.path_hover",
         "The key header's stretch button under the pointer.",
         "#2C8686", "#2C8686")
UI_COLOR(TimelineKeyHeaderPathCurve, "timeline.key_header.path_curve",
         "The curve on the key header's stretch button.",
         "#A8F0F0", "#A8F0F0")
UI_COLOR(TimelineKeyHeaderPathText, "timeline.key_header.path_text",
         "The key header's name of the picked stretches.",
         "#8CEBEB", "#8CEBEB")
UI_COLOR(TimelineOutsideRange, "timeline.outside_range",
         "Laid over the frames outside the scene.",
         "#00000033", "#00000033")
UI_COLOR(TimelinePreviewOutside, "timeline.preview.outside",
         "Laid over the frames outside the Preview Range.",
         "#A14D0040", "#A14D0040")
UI_COLOR(TimelinePreviewField, "timeline.preview.field",
         "The Preview Range's ends in the ruler.",
         "#A14D0066", "#A14D0066")
UI_COLOR(TimelinePreviewDrag, "timeline.preview.drag",
         "A Preview Range being dragged out (Ctrl Alt P).",
         "#D0803040", "#D0803040")
UI_COLOR(TimelineRecord, "timeline.record",
         "Auto-key's record dot.",
         "#D63C3C", "#D63C3C")
UI_COLOR(TimelineRecordRing, "timeline.record.ring",
         "The light ring round the record dot.",
         "#D8DCE4", "#D8DCE4")
UI_COLOR(TimelineActionActive, "timeline.action.active",
         "The action being edited, in the action bar.",
         "#8A5A1E", "#8A5A1E")
UI_COLOR(TimelineActionTint, "timeline.action.tint",
         "Laid over the timeline while an action is edited.",
         "#D08A2E14", "#D08A2E14")
UI_COLOR(TimelineFixActive, "timeline.fix.active",
         "The fix action being edited, in the action bar.",
         "#5E4896", "#5E4896")
UI_COLOR(TimelineFixText, "timeline.fix.text",
         "A fix action's name.",
         "#B9A4F0", "#B9A4F0")
UI_COLOR(TimelineGraphFrameDot, "timeline.graph.frame_dot",
         "Where the frames land on a key's stretch, in the key header's curve.",
         "#DDDDDDC8", "#DDDDDDC8")
UI_COLOR(TimelineGraphKeyHandle, "timeline.graph.key_handle",
         "The key header curve's handles for keys.",
         "#FF6B6B", "#FF6B6B")
UI_COLOR(TimelineGraphKeyCurve, "timeline.graph.key_curve",
         "The key header's curve for keys.",
         "#FFC2C2", "#FFC2C2")
UI_COLOR(TimelineGraphEnd, "timeline.graph.end",
         "The key header curve's end points.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(TimelineKeyHeaderKeys, "timeline.key_header.keys",
         "The key header's Keys button.",
         "#7D3434", "#7D3434")
UI_COLOR(TimelineKeyHeaderKeysHover, "timeline.key_header.keys_hover",
         "The key header's Keys button under the pointer.",
         "#964040", "#964040")
UI_COLOR(TimelineSelectedRowBack, "timeline.selected_row.back",
         "The Selected section's rows of selected bones and points.",
         "#C0303026", "#C0303026")
UI_COLOR(TimelineSelectedRowLine, "timeline.selected_row.line",
         "The line through a Selected section row.",
         "#D040406E", "#D040406E")
UI_COLOR(TimelineSelectedRowChannel, "timeline.selected_row.channel",
         "A Selected section row's name.",
         "#C030302D", "#C030302D")
UI_COLOR(TimelineSelectedRowText, "timeline.selected_row.text",
         "A Selected section row's name, at the top level.",
         "#FF9090", "#FF9090")
UI_COLOR(TimelineRowAlt, "timeline.row.alt",
         "Every other row of keys (Alternate Row Colours).",
         "lightness({timeline.region}, +2%)", "lightness({timeline.region}, +1.6%)")
UI_COLOR(TimelineChannelsAlt, "timeline.channels_alt",
         "Every other row of the timeline's names (Alternate Row Colours).",
         "lightness({timeline.channels}, +1.2%)", "lightness({timeline.channels}, +1%)")
UI_COLOR(TimelineChannelChanged, "timeline.channel.changed",
         "A row whose value was changed but not keyed.",
         "#6BDBD1", "#6BDBD1")
UI_COLOR(TimelineBarMissing, "timeline.bar.missing",
         "A bar whose target is missing (a draw order rule, a switch key).",
         "#803030C8", "#803030C8")
UI_COLOR(TimelineBarOrderFront, "timeline.bar.order_front",
         "A draw order rule putting a layer in front.",
         "#1D6E5ADC", "#1D6E5ADC")
UI_COLOR(TimelineBarOrderBack, "timeline.bar.order_back",
         "A draw order rule putting a layer behind.",
         "#4A428CDC", "#4A428CDC")
UI_COLOR(TimelineBarRig, "timeline.bar.rig",
         "A switch key left to the rig.",
         "#8C5A1EDC", "#8C5A1EDC")
UI_COLOR(TimelineBarByHand, "timeline.bar.by_hand",
         "A switch key set by hand.",
         "#1D6E6EDC", "#1D6E6EDC")
UI_COLOR(TimelineBarText, "timeline.bar.text",
         "Words on the timeline's bars.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(TimelineBarIkBase, "timeline.bar.ik_base",
         "An IK pin held at its base.",
         "#7F77DDC8", "#7F77DDC8")
UI_COLOR(TimelineBarIkBone, "timeline.bar.ik_bone",
         "An IK pin held to a bone.",
         "#FAC775C8", "#FAC775C8")
UI_COLOR(TimelineBarIkScene, "timeline.bar.ik_scene",
         "An IK pin held in the scene.",
         "#EF9F27C8", "#EF9F27C8")
UI_COLOR(TimelineHold, "timeline.hold",
         "A hold between two keys of the same value.",
         "#808080AA", "#808080AA")
UI_COLOR(TimelineHoldSelected, "timeline.hold.selected",
         "A hold between two selected keys.",
         "#C09030C8", "#C09030C8")
UI_COLOR(TimelinePin, "timeline.pin",
         "A pinned row's pin.",
         "#E04040", "#E04040")
UI_COLOR(TimelinePinHover, "timeline.pin_hover",
         "A pinned row's pin under the pointer.",
         "#FF7070", "#FF7070")
UI_COLOR(TimelineFilteredText, "timeline.filtered_text",
         "The row saying the filters and search take rows away.",
         "#FF7070", "#FF7070")
UI_COLOR(TimelineRangeBand, "timeline.range.band",
         "The frames a jump or a pick spans, laid over the rows.",
         "#FFC85012", "#FFC85012")
UI_COLOR(TimelineRangeEdge, "timeline.range.edge",
         "The band under the ruler over the frames a jump or a pick spans.",
         "#FFC85096", "#FFC85096")
UI_COLOR(TimelineScrollThumbHover, "timeline.scroll.thumb_hover",
         "The timeline's scroll bar under the pointer.",
         "#808080E6", "#808080E6")
/* Proportional editing and the Path Timing graph (named 2026-12-16). */
UI_COLOR(ProportionalCurve, "proportional.curve",
         "Proportional editing's falloff curves, in the header and its menu.",
         "{main.text}", "{main.text}")
UI_COLOR(ProportionalCurveOff, "proportional.curve_off",
         "The falloff curve while proportional editing is off.",
         "alpha({proportional.curve}, 36%)", "alpha({proportional.curve}, 36%)")
UI_COLOR(ProportionalCircle, "proportional.circle",
         "Proportional editing's circle round what is moved, in the viewport.",
         "#FFFFFF96", "#FFFFFF96")
UI_COLOR(ProportionalReachFill, "proportional.reach.fill",
         "The band proportional editing reaches over, in the timing chart.",
         "#FFFFFF10", "#FFFFFF10")
UI_COLOR(ProportionalReachEdge, "proportional.reach.edge",
         "The band's edges.",
         "#FFFFFF5A", "#FFFFFF5A")
UI_COLOR(ProportionalReachDot, "proportional.reach.dot",
         "The box round a dot it pulls (fainter the less it pulls).",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(ProportionalBlendFill, "proportional.blend.fill",
         "Shift click's blend reach, in the timing chart.",
         "#5096FF1E", "#5096FF1E")
UI_COLOR(ProportionalBlendEdge, "proportional.blend.edge",
         "The blend reach's edges.",
         "#5AA0FFC8", "#5AA0FFC8")
UI_COLOR(DropdownArrow, "dropdown.arrow",
         "A dropdown's arrow drawn by hand in a header.",
         "#CFCFCF", "#CFCFCF")
UI_COLOR(PathTimingStretch, "path_timing.stretch",
         "A stretch's line in the timing chart.",
         "#707070", "#707070")
UI_COLOR(PathTimingOffset, "path_timing.offset",
         "The line from a dot past its stretch back to its key.",
         "#909090A0", "#909090A0")
UI_COLOR(PathTimingPicked, "path_timing.picked",
         "A picked dot, key or pivot in the timing chart and graph.",
         "#FFA028", "#FFA028")
UI_COLOR(PathTimingDot, "path_timing.dot",
         "A dot in the timing chart.",
         "#FFFFFFDC", "#FFFFFFDC")
UI_COLOR(PathTimingKey, "path_timing.key",
         "A key in the timing chart and graph.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(PathTimingScaleDash, "path_timing.scale_dash",
         "The dashed line out to the pointer while scaling the timing.",
         "#FFFFFFC8", "#FFFFFFC8")
UI_COLOR(PathTimingScaleText, "path_timing.scale_text",
         "The factor by it.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(GraphOutside, "graph.outside",
         "The timing graph past the key and before the start.",
         "#2A2418", "#2A2418")
UI_COLOR(GraphEven, "graph.even",
         "The straight line in the timing graph, even timing.",
         "#96969678", "#96969678")
UI_COLOR(GraphCurve, "graph.curve",
         "The timing curve in the timing graph.",
         "#C8C8C8", "#C8C8C8")
UI_COLOR(GraphHandle, "graph.handle",
         "A point's handle line in the timing graph.",
         "#A0A0A0AA", "#A0A0A0AA")
UI_COLOR(GraphHandleDot, "graph.handle_dot",
         "A handle's end.",
         "#BEBEBEDC", "#BEBEBEDC")
UI_COLOR(GraphHandlePicked, "graph.handle_picked",
         "A picked handle's line.",
         "#FFAF5AE6", "#FFAF5AE6")
UI_COLOR(GraphHandleDotPicked, "graph.handle_dot_picked",
         "A picked handle's end.",
         "#FFAF5A", "#FFAF5A")
UI_COLOR(GraphPoint, "graph.point",
         "A point on the timing curve.",
         "#EBEBEB", "#EBEBEB")
UI_COLOR(GraphBoxFill, "graph.box.fill",
         "A box being dragged out to pick with, in the timing graph.",
         "#FFFFFF12", "#FFFFFF12")
UI_COLOR(GraphBoxEdge, "graph.box.edge",
         "The box's edge.",
         "#FFFFFF8C", "#FFFFFF8C")
UI_COLOR(BrushCircle, "brush.circle",
         "A brush's circle in a graph or chart (Grab).",
         "#FFFFFFC8", "#FFFFFFC8")
UI_COLOR(BrushCircleSmooth, "brush.circle_smooth",
         "A smoothing brush's circle.",
         "#8CBEFFDC", "#8CBEFFDC")
UI_COLOR(ModalLine, "modal.line",
         "The line from the pivot to the pointer while turning or scaling.",
         "#FFFFFF78", "#FFFFFF78")
/* Brush Settings (named 2026-12-16; it draws on its own dark panels, so these stay as they were in light themes). */
UI_COLOR(BrushSettingsMissing, "brush_settings.missing",
         "A brush whose tip shape is missing: its name and mark.",
         "#FF994D", "#FF994D")
UI_COLOR(BrushSettingsMultiDots, "brush_settings.multi_dots",
         "The dots marking a multi-brush's card.",
         "#C0C0C0", "#C0C0C0")
UI_COLOR(SearchHit, "search.hit",
         "Laid behind the words a search found.",
         "#FFCC3348", "#FFCC3348")
UI_COLOR(BrushSettingsRasterMark, "brush_settings.raster_mark",
         "The mark on a setting only raster layers use.",
         "#CC6670", "#CC6670")
UI_COLOR(BrushSettingsRenderedMark, "brush_settings.rendered_mark",
         "The mark on a setting only Rendered shading shows.",
         "#D0D0D0", "#D0D0D0")
UI_COLOR(BrushSettingsWasText, "brush_settings.was_text",
         "A setting's old name, after the word was.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(BrushSettingsChangedDot, "brush_settings.changed_dot",
         "The dot on an Advanced setting this brush changed.",
         "#E6A23C", "#E6A23C")
UI_COLOR(BrushSettingsKeptText, "brush_settings.kept_text",
         "An Advanced setting shown because this brush changed it.",
         "#F0C27A", "#F0C27A")
UI_COLOR(BrushSettingsDialLine, "brush_settings.dial.line",
         "An angle dial's line.",
         "#C8C8C8", "#C8C8C8")
UI_COLOR(BrushSettingsDialLineHot, "brush_settings.dial.line_hot",
         "An angle dial's line under the pointer.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(BrushSettingsDialRing, "brush_settings.dial.ring",
         "An angle dial's ring.",
         "#606060", "#606060")
UI_COLOR(BrushSettingsSwatchRing, "brush_settings.swatch_ring",
         "The dark ring round a brush layer's swatch.",
         "#0D0D0D", "#0D0D0D")
UI_COLOR(BrushSettingsEye, "brush_settings.eye",
         "A brush layer's eye.",
         "#D0D0D0", "#D0D0D0")
UI_COLOR(BrushSettingsEyeHidden, "brush_settings.eye_hidden",
         "A hidden brush layer's eye.",
         "#777777", "#777777")
UI_COLOR(BrushSettingsGrip, "brush_settings.grip",
         "The grip dots to drag a list by.",
         "#888888", "#888888")
UI_COLOR(BrushSettingsDash, "brush_settings.dash",
         "A dashed guide line in a picture.",
         "#888888", "#888888")
UI_COLOR(BrushSettingsCurveOff, "brush_settings.curve_off",
         "A dynamics input's curve while it is off.",
         "#5A5A5A", "#5A5A5A")
UI_COLOR(BrushSettingsPickedNote, "brush_settings.picked_note",
         "The note by a picked dynamics input.",
         "#B8C8E6", "#B8C8E6")
UI_COLOR(BrushSettingsInputName, "brush_settings.input_name",
         "A dynamics input's name in bold.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(BrushSettingsGrey, "brush_settings.grey",
         "Greyed words and marks drawn by hand.",
         "#9A9A9A", "#9A9A9A")
UI_COLOR(BrushSettingsWarningMark, "brush_settings.warning_mark",
         "The ! on the missing mark.",
         "#202020", "#202020")
UI_COLOR(BrushSettingsPreview, "brush_settings.preview",
         "Brush previews where a brush follows the drawing colour.",
         "{main.text}", "{main.text}")
UI_COLOR(BrushSettingsPreviewBack, "brush_settings.preview.back",
         "Behind a brush preview in its own well (a shape's Brush row).",
         "{main.field}", "{main.field}")
UI_COLOR(BrushSettingsPreviewEdge, "brush_settings.preview.edge",
         "The Animation preview's edge.",
         "mix({brush_settings.preview.back}, {main.text}, 10%)", "mix({brush_settings.preview.back}, {main.text}, 10%)")
UI_COLOR(BrushSettingsPadBack, "brush_settings.pad.back",
         "The scratch pad's paper.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(BrushSettingsPadButtonHover, "brush_settings.pad.button_hover",
         "A pad button under the pointer.",
         "#000000", "#000000")
UI_COLOR(BrushSettingsPadIcon, "brush_settings.pad.icon",
         "A button's icon on the pad.",
         "#505050", "#505050")
UI_COLOR(BrushSettingsSectionsBack, "brush_settings.sections.back",
         "Behind the sections down the left and the heading strip.",
         "mix({main.area}, {main.bar}, 25%)", "mix({main.area}, {main.bar}, 25%)")
UI_COLOR(BrushSettingsHeading, "brush_settings.heading",
         "Headings over sections and rows, and group names down the left.",
         "{main.text}", "{main.text}")
UI_COLOR(BrushSettingsCardName, "brush_settings.card.name",
         "A brush card's name.",
         "#C8C8C8DC", "#C8C8C8DC")
UI_COLOR(BrushSettingsCardEdge, "brush_settings.card.edge",
         "A brush card's edge.",
         "#808080", "#808080")
UI_COLOR(BrushSettingsCardHoverEdge, "brush_settings.card.hover_edge",
         "A brush card's edge under the pointer.",
         "#5A5A5A", "#5A5A5A")
UI_COLOR(BrushSettingsCardText, "brush_settings.card.text",
         "A preset card's name.",
         "#E6E6E6", "#E6E6E6")
UI_COLOR(BrushSettingsCardButton, "brush_settings.card_button",
         "A button on a card: the Shape panel brush preview's Brush Settings.",
         "#333333D7", "#333333D7")
UI_COLOR(BrushSettingsCardButtonHot, "brush_settings.card_button_hot",
         "A button on a card under the pointer.",
         "#606060EB", "#606060EB")
UI_COLOR(BrushSettingsDragRow, "brush_settings.drag_row",
         "A row being dragged, raised over the others.",
         "#3A3A3A", "#3A3A3A")
UI_COLOR(BrushSettingsNewGroupText, "brush_settings.new_group_text",
         "New group menu items.",
         "#A8A8A8", "#A8A8A8")
UI_COLOR(BrushSettingsGroupsBack, "brush_settings.groups.back",
         "Behind the brush groups.",
         "#232323", "#232323")
/* Shades of the Accent Color (named 2026-12-16; worked out from the Accent Fill, so they follow it). */
UI_COLOR(AccentLine, "accent.line",
         "Light accent lines: the drop line, picked shapes in the viewport.",
         "saturation(lightness({accent.fill}, +23%), 155%)", "saturation(lightness({accent.fill}, +23%), 155%)")
UI_COLOR(AccentText, "accent.text",
         "Pale accent words (Brush Settings' pen marks and notes).",
         "saturation(lightness({accent.fill}, +27.5%), 95%)", "saturation(lightness({accent.fill}, +27.5%), 95%)")
UI_COLOR(AccentShown, "accent.shown",
         "What is shown or linked (a switch's shown drawing, a linked chain).",
         "saturation(lightness({accent.fill}, +21.5%), 125%)", "saturation(lightness({accent.fill}, +21.5%), 125%)")
UI_COLOR(AccentOutline, "accent.outline",
         "A picked card's or picture's outline, and the taper bar's marks.",
         "saturation(lightness({accent.fill}, +14%), 160%)", "saturation(lightness({accent.fill}, +14%), 160%)")
UI_COLOR(AccentCard, "accent.card",
         "A picked brush card.",
         "saturation(lightness({accent.fill}, -9.5%), 65%)", "saturation(lightness({accent.fill}, -9.5%), 65%)")
UI_COLOR(AccentFlashFill, "accent.flash.fill",
         "The row a jump lands on, flashed (fading out).",
         "{accent.fill}", "{accent.fill}")
UI_COLOR(AccentFlashEdge, "accent.flash.edge",
         "The flashed row's edge.",
         "saturation(lightness({accent.fill}, +14.5%), 105%)", "saturation(lightness({accent.fill}, +14.5%), 105%)")
UI_COLOR(RasterSelectArea, "raster_select.area",
         "A raster selection's area while it is made (its fill at 30%).",
         "saturation(lightness({accent.fill}, +17%), 175%)", "saturation(lightness({accent.fill}, +17%), 175%)")
UI_COLOR(GizmoInk, "gizmo.ink",
         "The transform gizmo's line and its parts' dark ring.",
         "saturation(lightness({accent.fill}, -28%), 60%)", "saturation(lightness({accent.fill}, -28%), 60%)")
UI_COLOR(GizmoRim, "gizmo.rim",
         "The ring round the transform gizmo.",
         "lightness({accent.fill}, +14.5%)", "lightness({accent.fill}, +14.5%)")
UI_COLOR(GizmoStep, "gizmo.step",
         "What a turn stopped on: a 45 degree step.",
         "saturation(lightness({accent.fill}, +12.5%), 205%)", "saturation(lightness({accent.fill}, +12.5%), 205%)")
UI_COLOR(TimelineMediaSelected, "timeline.media.selected",
         "A selected clip in the timeline.",
         "#86C4D6", "#86C4D6")
/* Properties, panels and the status bar (named 2026-12-16). */
UI_COLOR(GripDots, "grip.dots",
         "The dots of a grip to drag a card or row by.",
         "#A0A0A0C8", "#A0A0A0C8")
UI_COLOR(ControllerBoxBack, "controller.box.back",
         "A 2 Axis Controller's box in the Bone Actions tab.",
         "#1010103C", "#1010103C")
UI_COLOR(ControllerBoxGuide, "controller.box.guide",
         "The guide lines across it.",
         "#FFFFFF32", "#FFFFFF32")
UI_COLOR(ControllerKnob, "controller.knob",
         "Its knob.",
         "#F0F0F0E6", "#F0F0F0E6")
UI_COLOR(ControllerSpot, "controller.spot",
         "A spot's outline.",
         "#C8C8C8DC", "#C8C8C8DC")
UI_COLOR(ControllerSpotLit, "controller.spot_lit",
         "A spot's outline under the pointer.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(PointsMark, "points.mark",
         "The teal points are marked with (the Show Points icon).",
         "#2EC4B6", "#2EC4B6")
UI_COLOR(MeshMark, "mesh.mark",
         "The orange a drawing's mesh is drawn in (the Show Mesh icon).",
         "#E89A3C", "#E89A3C")
UI_COLOR(MaskSwatchFill, "mask.swatch.fill",
         "A mask step's shape swatch.",
         "#D8D8D8", "#D8D8D8")
UI_COLOR(MaskSwatchWhite, "mask.swatch.white",
         "A mask step that adds (white).",
         "#F2F2F2", "#F2F2F2")
UI_COLOR(MaskSwatchBlack, "mask.swatch.black",
         "A mask step that takes away (black).",
         "#101010", "#101010")
UI_COLOR(MaskSwatchGrey, "mask.swatch.grey",
         "Any other mask step.",
         "#5A5A5A", "#5A5A5A")
UI_COLOR(MaskSwatchEdge, "mask.swatch.edge",
         "A mask swatch's edge.",
         "#909090", "#909090")
UI_COLOR(AffectedCount, "affected.count",
         "How many things move a field, by its Affected By arrow.",
         "#6FD3C4", "#6FD3C4")
UI_COLOR(PropertiesNote, "properties.note",
         "A warning mark or note on a row.",
         "{text.notice}", "{text.notice}")
UI_COLOR(PanelArrow, "panel.arrow",
         "A panel header's arrow drawn by hand.",
         "#B0B0B0", "#B0B0B0")
UI_COLOR(PropertiesTreeLine, "properties.tree_line",
         "The line down a list's nested rows.",
         "#666666", "#666666")
UI_COLOR(PropertiesCornerMark, "properties.corner_mark",
         "The corner triangle on a thumbnail.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(PanelBoxOutline, "panel.box_outline",
         "A panel box's faint rim.",
         "#FFFFFF12", "#FFFFFF12")
UI_COLOR(PanelBoxBand, "panel.box_band",
         "The band under a panel box's header.",
         "#0000001F", "#0000001F")
UI_COLOR(SelectedRowTint, "selected_row.tint",
         "Laid over a row that marks the selected bones' and points' keys.",
         "#C0303028", "#C0303028")
UI_COLOR(IconButton, "icon_button",
         "A small icon button drawn by hand (a pin, a state).",
         "#C8C8C8", "#C8C8C8")
UI_COLOR(IconButtonHover, "icon_button.hover",
         "Under the pointer.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(ReportError, "report.error",
         "An error report's box in the status bar.",
         "#9B1C1C", "#9B1C1C")
UI_COLOR(ReportWarning, "report.warning",
         "A warning report's box.",
         "#AC8737", "#AC8737")
UI_COLOR(ReportInfo, "report.info",
         "Any other report's box.",
         "#28487D", "#28487D")
UI_COLOR(ReportInk, "report.ink",
         "A report's icon.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(ReportText, "report.text",
         "A report's words.",
         "#CCCCCC", "#CCCCCC")
UI_COLOR(ActionPanelText, "action_panel.text",
         "The Adjust Last Operation panel's heading and chevron.",
         "#D9D9D9", "#D9D9D9")
UI_COLOR(CursorInk, "cursor.ink",
         "Marks drawn by the pointer (an eyedropper, its circle and words).",
         "#FFFFFFE6", "#FFFFFFE6")
UI_COLOR(CursorShadow, "cursor.shadow",
         "The dark ring under them.",
         "#000000DC", "#000000DC")
UI_COLOR(CursorText, "cursor.text",
         "Words by the pointer on their dark label.",
         "#FFFFFFEB", "#FFFFFFEB")
UI_COLOR(OverlayScrollThumb, "overlay_scroll.thumb",
         "A scroll bar laid over a list, fading in and out.",
         "#545454", "#545454")
UI_COLOR(OverlayScrollThumbActive, "overlay_scroll.thumb_active",
         "Being dragged.",
         "#595959", "#595959")
/* Clips, layers, shelves, the console and the canvas's tool marks (named 2026-12-16; canvas.* are drawn over the drawing, so they stay as they were in light themes). */
UI_COLOR(TimelineClipText, "timeline.clip.text",
         "A clip's name.",
         "#F2F2F2", "#F2F2F2")
UI_COLOR(TimelineClipMissing, "timeline.clip.missing",
         "A clip whose file is missing.",
         "#A03030E6", "#A03030E6")
UI_COLOR(TimelineClipVideo, "timeline.clip.video",
         "A video clip.",
         "#325586", "#325586")
UI_COLOR(TimelineClipSequence, "timeline.clip.sequence",
         "An image sequence clip, and a frame-by-frame layer's drawings.",
         "#2A6E69", "#2A6E69")
UI_COLOR(TimelineClipAudio, "timeline.clip.audio",
         "A sound clip.",
         "#356B3C", "#356B3C")
UI_COLOR(TimelineClipImage, "timeline.clip.image",
         "An image clip.",
         "#5E4484", "#5E4484")
UI_COLOR(TimelineClipThumbs, "timeline.clip.thumbs",
         "Laid over a clip's pictures (white shows them as they are).",
         "#FFFFFFC8", "#FFFFFFC8")
UI_COLOR(TimelineClipSound, "timeline.clip.sound",
         "A clip's loudness.",
         "#B8F0B8BE", "#B8F0B8BE")
UI_COLOR(TimelineClipPastEnd, "timeline.clip.past_end",
         "Past a file's end, where it is hidden.",
         "#00000078", "#00000078")
UI_COLOR(TimelineClipHatch, "timeline.clip.hatch",
         "The hatching past a file's end.",
         "#FFFFFF32", "#FFFFFF32")
UI_COLOR(TimelineClipPastEndText, "timeline.clip.past_end_text",
         "Hold, Loop or Hidden past a file's end.",
         "#E0E0E0C8", "#E0E0E0C8")
UI_COLOR(TimelineClipMissingHatch, "timeline.clip.missing_hatch",
         "The hatching over a missing clip.",
         "#00000046", "#00000046")
UI_COLOR(TimelineClipNameBack, "timeline.clip.name_back",
         "The dark backing under a clip's name.",
         "#00000078", "#00000078")
UI_COLOR(TimelineClipRefused, "timeline.clip.refused",
         "A clip that can't be dropped there.",
         "#E04040", "#E04040")
UI_COLOR(TimelineClipShadowEdge, "timeline.clip.shadow_edge",
         "The dark edge round a clip not picked.",
         "#000000A0", "#000000A0")
UI_COLOR(TimelineClipFileFill, "timeline.clip.file_fill",
         "The whole file behind a clip being trimmed.",
         "#FFFFFF16", "#FFFFFF16")
UI_COLOR(TimelineClipFileEdge, "timeline.clip.file_edge",
         "Its edge.",
         "#FFFFFF46", "#FFFFFF46")
UI_COLOR(TimelineClipNewEdge, "timeline.clip.new_edge",
         "The dashed edge of a clip about to be added.",
         "#FFFFFFDC", "#FFFFFFDC")
UI_COLOR(TimelineClipNewTextBack, "timeline.clip.new_text_back",
         "Behind the words saying what will be added.",
         "#000000AA", "#000000AA")
UI_COLOR(CanvasDashDark, "canvas.dash.dark",
         "Under a tool's dashed line (raster selections).",
         "#000000", "#000000")
UI_COLOR(CanvasDashLight, "canvas.dash.light",
         "A tool's dashed line.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(CanvasNoteBack, "canvas.note.back",
         "A note's card over the drawing.",
         "#181818EB", "#181818EB")
UI_COLOR(CanvasSelectFill, "canvas.select.fill",
         "Inside a selection being made.",
         "#FFFFFF0F", "#FFFFFF0F")
UI_COLOR(CanvasAreaShadow, "canvas.area_shadow",
         "Under a raster selection's area.",
         "#0000008C", "#0000008C")
UI_COLOR(RasterSelectIcon, "raster_select.icon",
         "The raster selection tools' gold.",
         "#CCA563", "#CCA563")
UI_COLOR(RasterSelectIconActive, "raster_select.icon_active",
         "Their gold while the tool is in use.",
         "#FFB43A", "#FFB43A")
UI_COLOR(CanvasBridgeUnder, "canvas.bridge.under",
         "Under a fill's gap bridge.",
         "#FFFFFF6E", "#FFFFFF6E")
UI_COLOR(CanvasBridge, "canvas.bridge",
         "A fill's gap bridge.",
         "#2878FFC8", "#2878FFC8")
UI_COLOR(LayersGuideHidden, "layers.guide_hidden",
         "A guide layer's camera while the viewport hides guides.",
         "#B8E6F2", "#B8E6F2")
UI_COLOR(LayersWarningInk, "layers.warning_ink",
         "The ! on a layer's warning mark.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(MenuDanger, "menu.danger",
         "A menu item that deletes.",
         "#FF8A80", "#FF8A80")
UI_COLOR(LayersRule, "layers.rule",
         "The line under the pinned rows.",
         "#FFFFFF18", "#FFFFFF18")
UI_COLOR(LayersFound, "layers.found",
         "The ring round a layer just found (fading out).",
         "#FFFFFFDC", "#FFFFFFDC")
UI_COLOR(LayersReferenceChanged, "layers.reference_changed",
         "The dot on a reference with changes of its own.",
         "#6BDBD1", "#6BDBD1")
UI_COLOR(LayersMoreCount, "layers.more_count",
         "How many more there are, past the row's end.",
         "#707070", "#707070")
UI_COLOR(LayersLink, "layers.link",
         "The chain on layers linked by name.",
         "#4FC8C8", "#4FC8C8")
UI_COLOR(AssetShelfTagText, "asset_shelf.tag_text",
         "A tag's words.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(AssetShelfPlus, "asset_shelf.plus",
         "The + tile.",
         "#707070", "#707070")
UI_COLOR(AssetShelfPlusPicked, "asset_shelf.plus_picked",
         "The + tile with something selected.",
         "#C0C0C0", "#C0C0C0")
UI_COLOR(AssetShelfHover, "asset_shelf.hover",
         "A tile's edge under the pointer.",
         "#F0F0F0A0", "#F0F0F0A0")
UI_COLOR(AssetShelfPicked, "asset_shelf.picked",
         "A picked tile's edge.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(AssetShelfName, "asset_shelf.name",
         "A pose's name.",
         "#C8C8C8", "#C8C8C8")
UI_COLOR(AssetShelfChildName, "asset_shelf.child_name",
         "A drawing's name.",
         "#B0B0B0", "#B0B0B0")
UI_COLOR(AssetShelfChildPicked, "asset_shelf.child_picked",
         "A picked drawing's name.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(CanvasTextHandle, "canvas.text.handle",
         "A text box's side handle.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(CanvasTextHandleLit, "canvas.text.handle_lit",
         "Under the pointer or dragged.",
         "#FFA530", "#FFA530")
UI_COLOR(CanvasTextHandleBack, "canvas.text.handle_back",
         "Its dark backing.",
         "#000000A0", "#000000A0")
UI_COLOR(CanvasTextBox, "canvas.text.box",
         "A text layer's box (fainter with no set width).",
         "#FFFFFF96", "#FFFFFF96")
UI_COLOR(CanvasTextBoxOther, "canvas.text.box_other",
         "Other text layers' boxes.",
         "#FFFFFF5A", "#FFFFFF5A")
UI_COLOR(CanvasTextCaret, "canvas.text.caret",
         "The text caret.",
         "#101010", "#101010")
UI_COLOR(CanvasTextCaretRim, "canvas.text.caret_rim",
         "The caret's rim.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(CanvasBoxRemoveLine, "canvas.box.remove_line",
         "A box taking away from the selection: its dashed line.",
         "#FF8C8CD8", "#FF8C8CD8")
UI_COLOR(CanvasBoxRemoveFill, "canvas.box.remove_fill",
         "Its inside.",
         "#FF50501A", "#FF50501A")
UI_COLOR(CanvasBoxFill, "canvas.box.fill",
         "A selection box's inside.",
         "#FFFFFF14", "#FFFFFF14")
UI_COLOR(CanvasBoxLine, "canvas.box.line",
         "A selection box's line.",
         "#FFFFFFA0", "#FFFFFFA0")
UI_COLOR(CanvasBoxRemoveTag, "canvas.box.remove_tag",
         "The - tag by a box taking away.",
         "#AA3333", "#AA3333")
UI_COLOR(CanvasBoxTagIcon, "canvas.box.tag_icon",
         "The + or - on the tag.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(FindSwatchEdge, "find.swatch_edge",
         "A colour's swatch edge in Find Colours.",
         "#808080C8", "#808080C8")
UI_COLOR(FindPicked, "find.picked",
         "What Find Colours will pick, and its card's edge (its fill at 16%).",
         "#E8913A", "#E8913A")
UI_COLOR(PreferencesPadInk, "preferences.pad_ink",
         "The pen pressure pad's lines in a dark theme.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(PreferencesChanged, "preferences.changed",
         "The mark on a changed setting, and the Only Changed button.",
         "#E8913A", "#E8913A")
UI_COLOR(ConsoleInput, "console.input",
         "What was typed in the Console.",
         "#F2F2F2", "#F2F2F2")
UI_COLOR(ConsoleOutput, "console.output",
         "What it printed.",
         "#71A8FF", "#71A8FF")
UI_COLOR(ConsoleInfo, "console.info",
         "Its notes.",
         "#95D600", "#95D600")
UI_COLOR(ConsoleError, "console.error",
         "Its errors.",
         "#FF4D84", "#FF4D84")
UI_COLOR(ToolShelfTile, "tool_shelf.tile",
         "A tool tile in the shelf.",
         "#F2F2F2", "#F2F2F2")
UI_COLOR(ToolShelfTileHover, "tool_shelf.tile_hover",
         "A tile's edge under the pointer.",
         "#909090", "#909090")
UI_COLOR(ShelfArrow, "shelf.arrow",
         "The arrow on the Sculpt and Motion Path shelves' tiles.",
         "#E0A020", "#E0A020")
UI_COLOR(DragShadow, "drag.shadow",
         "The shadow under a row being dragged.",
         "#00000046", "#00000046")
/* The viewport: its header, toolbar menus and pie, and the marks it draws over the drawing (named 2026-12-16; drawn over the canvas, so they stay as they were in light themes). */
UI_COLOR(CanvasInk, "canvas.ink",
         "Marks and words over the drawing (a brush's circle, a readout).",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(CanvasInkShadow, "canvas.ink_shadow",
         "The dark rim under them.",
         "#141414", "#141414")
UI_COLOR(CanvasShade, "canvas.shade",
         "Dark shading over the drawing: rims, backings, outlines.",
         "#000000", "#000000")
UI_COLOR(CanvasInkDark, "canvas.ink_dark",
         "Dark points and rims.",
         "#101010", "#101010")
UI_COLOR(CanvasPicked, "canvas.picked",
         "What is picked on a path or curve: keys, dots and handles.",
         "#FFA028", "#FFA028")
UI_COLOR(CanvasWire, "canvas.wire",
         "A drawing's wires.",
         "#202020AA", "#202020AA")
UI_COLOR(CanvasPoint, "canvas.point",
         "A drawing's points.",
         "#101010E6", "#101010E6")
UI_COLOR(CanvasBrushInvert, "canvas.brush_invert",
         "A brush's circle while it works the other way (Ctrl).",
         "#FF6050E6", "#FF6050E6")
UI_COLOR(PathLine, "path.line",
         "A motion path's line between its dots.",
         "#DCDCDC5A", "#DCDCDC5A")
UI_COLOR(PathKey, "path.key",
         "A key on a motion path.",
         "#1F5FD6", "#1F5FD6")
UI_COLOR(PathKeyPicked, "path.key_picked",
         "A picked key on a motion path.",
         "#8CC8FF", "#8CC8FF")
UI_COLOR(PathBreakdown, "path.breakdown",
         "A breakdown on a motion path.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(ToolIconSelectDashes, "tool_icon.select_dashes",
         "The Select tool icon's dashed box.",
         "#FFB02B", "#FFB02B")
UI_COLOR(ToolIconDark, "tool_icon.dark",
         "The dark tip on a tool icon.",
         "#202020", "#202020")
UI_COLOR(ToolIconCursorRed, "tool_icon.cursor_red",
         "The Cursor tool icon's red ring.",
         "{icon.part.cursor_bright}", "{icon.part.cursor_bright}")
UI_COLOR(ToolIconDotRed, "tool_icon.dot_red",
         "A tool icon's red dot.",
         "#E03030", "#E03030")
UI_COLOR(ToolIconDotGreen, "tool_icon.dot_green",
         "A tool icon's green dot.",
         "#40D040", "#40D040")
UI_COLOR(ToolIconDotBlue, "tool_icon.dot_blue",
         "A tool icon's blue dot.",
         "#3050E0", "#3050E0")
UI_COLOR(ToolIconPrimitive, "tool_icon.primitive",
         "The shape tools' icons.",
         "#75FFAF", "#75FFAF")
UI_COLOR(AnnotateGuide, "annotate.guide",
         "The Annotate tool's guide marks.",
         "#6FC8FF", "#6FC8FF")
UI_COLOR(ToolbarMenuHover, "toolbar.menu.hover",
         "A row in the toolbar's menu under the pointer.",
         "#323232", "#323232")
UI_COLOR(ToolbarMenuBack, "toolbar.menu.back",
         "The toolbar's menu.",
         "#181818F7", "#181818F7")
UI_COLOR(ToolbarMenuHeading, "toolbar.menu.heading",
         "A heading in it.",
         "#8C8C8C", "#8C8C8C")
UI_COLOR(ToolbarMenuText, "toolbar.menu.text",
         "Its words and tile names.",
         "#E6E6E6", "#E6E6E6")
UI_COLOR(ToolbarTray, "toolbar.tray",
         "The tray of a tool's presets.",
         "#313131", "#313131")
UI_COLOR(ToolbarTrayStripe, "toolbar.tray_stripe",
         "Every other row in it.",
         "#343434", "#343434")
UI_COLOR(ToolbarTrayHover, "toolbar.tray_hover",
         "A preset under the pointer.",
         "#FFFFFF17", "#FFFFFF17")
UI_COLOR(ToolbarCornerMark, "toolbar.corner_mark",
         "The corner triangle on a tool with more under it.",
         "#B0B0B0", "#B0B0B0")
UI_COLOR(HeaderSwatchEdge, "header.swatch_edge",
         "A colour swatch's edge in the header.",
         "#000000A0", "#000000A0")
UI_COLOR(PressureCurveBack, "pressure_curve.back",
         "The pen pressure curve's box.",
         "#1E1E1E", "#1E1E1E")
UI_COLOR(PressureCurveGrid, "pressure_curve.grid",
         "Its grid.",
         "#3A3A3A", "#3A3A3A")
UI_COLOR(PressureCurveMiddle, "pressure_curve.middle",
         "Its middle lines.",
         "#808080", "#808080")
UI_COLOR(PressureCurveLine, "pressure_curve.line",
         "The curve.",
         "#E6E6E6", "#E6E6E6")
UI_COLOR(PressureCurveEdge, "pressure_curve.edge",
         "The box's edge.",
         "#606060", "#606060")
UI_COLOR(HeaderPadlock, "header.padlock",
         "The header's padlock.",
         "#E6E6E6", "#E6E6E6")
UI_COLOR(AnnotateHandleBack, "annotate.handle_back",
         "Behind a note's handle.",
         "#202020DC", "#202020DC")
UI_COLOR(CanvasSnap, "canvas.snap",
         "The ring where a drag snapped.",
         "#FFD040", "#FFD040")
UI_COLOR(QuickShapeButton, "quick_shape.button",
         "A quick shape's switch.",
         "#2B2B2BEB", "#2B2B2BEB")
UI_COLOR(QuickShapeButtonHover, "quick_shape.button_hover",
         "Under the pointer.",
         "#505050F5", "#505050F5")
UI_COLOR(QuickShapeText, "quick_shape.text",
         "Its words.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(PickerRed, "picker.red",
         "The R of the colour picker's RGB button, and where HSV's rainbow begins.",
         "#F07A75", "#F07A75")
UI_COLOR(PickerYellow, "picker.yellow",
         "The yellow in its HSV button's rainbow.",
         "#CFE06A", "#CFE06A")
UI_COLOR(PickerGreen, "picker.green",
         "The G of its RGB button.",
         "#74D674", "#74D674")
UI_COLOR(PickerCyan, "picker.cyan",
         "The cyan in its HSV button's rainbow.",
         "#66DCDD", "#66DCDD")
UI_COLOR(PickerBlue, "picker.blue",
         "The B of its RGB button.",
         "#86A0FF", "#86A0FF")
UI_COLOR(PickerViolet, "picker.violet",
         "Where its HSV button's rainbow ends.",
         "#CF7AE6", "#CF7AE6")
UI_COLOR(PickerLabA, "picker.lab_a",
         "The a of its Lab button.",
         "#EA8FB0", "#EA8FB0")
UI_COLOR(PickerLabB, "picker.lab_b",
         "The b of its Lab button.",
         "#ECC65E", "#ECC65E")
UI_COLOR(PickerMark, "picker.mark",
         "The marks on its sliders and square.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(PickerMarkRim, "picker.mark_rim",
         "The dark rim round them.",
         "#000000B3", "#000000B3")
UI_COLOR(GradientPicked, "gradient.picked",
         "A picked colour stop.",
         "#FFA133", "#FFA133")
UI_COLOR(GradientStopRim, "gradient.stop_rim",
         "Stop Rim: the edge round each stop's drop under the Stops panel's bar.",
         "#141414", "#141414")
UI_COLOR(GradientStopRimPicked, "gradient.stop_rim_picked",
         "The picked stop's drop's edge.",
         "{accent.line}", "{accent.line}")
UI_COLOR(GradientTick, "gradient.tick",
         "Each midpoint's diamond on the Stops panel's bar.",
         "#C8C8C8", "#C8C8C8")
UI_COLOR(GradientTickRim, "gradient.tick_rim",
         "Its edge.",
         "#141414", "#141414")
UI_COLOR(GradientTickPicked, "gradient.tick_picked",
         "The midpoint after the picked stop, its edge too.",
         "{accent.line}", "{accent.line}")
UI_COLOR(ViewCursorRed, "view_cursor.red",
         "The 2D cursor's red ring.",
         "{icon.part.cursor_bright}", "{icon.part.cursor_bright}")
UI_COLOR(SculptSurfaceGhost, "sculpt.surface_ghost",
         "The surface a sculpt keeps to.",
         "#7FE6FFAA", "#7FE6FFAA")
UI_COLOR(SculptBrushInvert, "sculpt.brush_invert",
         "A sculpt brush's circle while it works the other way.",
         "#80B0FFDC", "#80B0FFDC")
UI_COLOR(RasterWarpMesh, "raster_warp.mesh",
         "The raster warp's mesh.",
         "#78AAFFBE", "#78AAFFBE")
UI_COLOR(RasterWarpPinned, "raster_warp.pinned",
         "Its edges while they are pinned.",
         "#E64646", "#E64646")
UI_COLOR(BoneFill, "bone.fill",
         "A bone (weight tools).",
         "#9A9A9A96", "#9A9A9A96")
UI_COLOR(BoneEdge, "bone.edge",
         "A bone's edge.",
         "#101010DC", "#101010DC")
UI_COLOR(BoneSelected, "bone.selected",
         "A selected bone.",
         "#FF8C00BE", "#FF8C00BE")
UI_COLOR(BoneActive, "bone.active",
         "The active bone.",
         "#FFC050DC", "#FFC050DC")
UI_COLOR(CanvasSetupFrame, "canvas.setup_frame",
         "The red border round the view where edits change frame 0's setup.",
         "#D63C3C", "#D63C3C")
UI_COLOR(CanvasPoseFrame, "canvas.pose_frame",
         "The orange border round the view, and the playhead, posing on frame 0.",
         "#F2922E", "#E07A10")
UI_COLOR(BoneGhost, "bone.ghost",
         "Bones shown faintly.",
         "#80808078", "#80808078")
UI_COLOR(BoneSwung, "bone.swung",
         "Where bones are swung to.",
         "#8CC8FFC8", "#8CC8FFC8")
UI_COLOR(BoneSwungFill, "bone.swung_fill",
         "Inside them.",
         "#8CC8FF28", "#8CC8FF28")
UI_COLOR(BoneLookAt, "bone.look_at",
         "The line to what a bone looks at.",
         "#60C0FF8C", "#60C0FF8C")
UI_COLOR(BoneShapeLimit, "bone.shape_limit",
         "A Look At or Limit to Shape constraint's shape.",
         "#E82020C8", "#E82020C8")
UI_COLOR(BoneActionRange, "bone.action_range",
         "The picked bone's action range one way (counterclockwise, Forward, Left).",
         "#FFA033C8", "#D97A00DC")
UI_COLOR(BoneActionRangeOther, "bone.action_range_other",
         "The same the other way (clockwise, Back, Right).",
         "#6BB36BC8", "#2F8A2FDC")
UI_COLOR(BoneActionLoop, "bone.action_loop",
         "A looping action's round or track, and a looping slide's steps.",
         "#4FC3C7C8", "#1F8F94DC")
UI_COLOR(BoneJointOff, "bone.joint_off",
         "A bone's end not picked.",
         "#2A2A2AE6", "#2A2A2AE6")
UI_COLOR(GizmoMiddle, "gizmo.middle",
         "The transform gizmo's middles.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(GizmoFit, "gizmo.fit",
         "What a turn stopped on: a fit.",
         "#8BDC00", "#8BDC00")
UI_COLOR(GizmoPivotWas, "gizmo.pivot_was",
         "Where the pivot was.",
         "#A0A0A0E6", "#A0A0A0E6")
UI_COLOR(LabelText, "label.text",
         "Words on a label over the view (readouts, notes).",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(PieText, "pie.text",
         "A pie menu's words.",
         "#D9D9D9", "#D9D9D9")
UI_COLOR(PieTextLit, "pie.text_lit",
         "Under the pointer.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(PieDim, "pie.dim",
         "Greyed in a pie menu.",
         "#8C8C8C", "#8C8C8C")
UI_COLOR(PieGrey, "pie.grey",
         "Its quiet marks.",
         "#6A6A6A", "#6A6A6A")
UI_COLOR(PieIcon, "pie.icon",
         "The tool pie's icons.",
         "#E6E6E6", "#E6E6E6")
UI_COLOR(BoneCurve, "bone.curve",
         "A bendy bone's curve and handles.",
         "#6FD3C9", "#6FD3C9")
UI_COLOR(BoneCurveHandleOff, "bone.curve_handle_off",
         "A handle not under the pointer.",
         "#2A2A2A", "#2A2A2A")
UI_COLOR(BoneKeptBody, "bone.kept_body",
         "While Head or Tail is changed: the part of the bone that takes the stretch.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(BoneKeptHead, "bone.kept_head",
         "While Head or Tail is changed: the part by the head that keeps its size.",
         "#35A3A5", "#35A3A5")
UI_COLOR(BoneKeptTail, "bone.kept_tail",
         "While Head or Tail is changed: the part by the tail that keeps its size.",
         "#E0953A", "#E0953A")
UI_COLOR(IkEnd, "ik.end",
         "IK ends.",
         "#EF9F27", "#EF9F27")
UI_COLOR(IkBase, "ik.base",
         "IK bases.",
         "#7F77DD", "#7F77DD")
UI_COLOR(IkPicked, "ik.picked",
         "A picked IK dot.",
         "#BFE0FF", "#BFE0FF")
UI_COLOR(IkDark, "ik.dark",
         "IK dots' dark middles.",
         "#2A2A2A", "#2A2A2A")
UI_COLOR(IkPinText, "ik.pin_text",
         "Pin on an IK dot not pinned.",
         "#DDDDDD", "#DDDDDD")
UI_COLOR(LimitArc, "limit.arc",
         "A Limit Angle arc (its fill at 16%).",
         "#6FBF73", "#6FBF73")
UI_COLOR(LimitAtEnd, "limit.at_end",
         "A Limit Angle line held at its end.",
         "#E06C6C", "#E06C6C")
UI_COLOR(LayerGridAcross, "layer_grid.across",
         "A layer's grid: the line across.",
         "#5AB43CAA", "#5AB43CAA")
UI_COLOR(LayerGridUp, "layer_grid.up",
         "A layer's grid: the line up.",
         "#D84A4AAA", "#D84A4AAA")
UI_COLOR(FollowPoint, "follow.point",
         "A Follow Point's dot.",
         "#6FC8FF", "#6FC8FF")
UI_COLOR(DeformRangeTint, "deform.range_tint",
         "A deform's range, tinted over what it bends.",
         "#FF8A20", "#FF8A20")
UI_COLOR(DeformInfluenceTint, "deform.influence_tint",
         "A deform's influence, tinted.",
         "#B070FF", "#B070FF")
UI_COLOR(DeformRangeLine, "deform.range_line",
         "A deform's range lines.",
         "#FFB060DC", "#FFB060DC")
UI_COLOR(DeformGrid, "deform.grid",
         "A deform's grid not bent.",
         "#B0B0B06E", "#B0B0B06E")
UI_COLOR(NavigationStrip, "navigation.strip",
         "The navigation bar's see-through strip.",
         "#20202099", "#20202099")
UI_COLOR(NavigationHover, "navigation.hover",
         "A button on it under the pointer.",
         "#FFFFFF2E", "#FFFFFF2E")
UI_COLOR(NavigationLocked, "navigation.locked",
         "The lock while the camera is locked to the view.",
         "#E0453F", "#E0453F")
UI_COLOR(NavigationIcon, "navigation.icon",
         "Its icons.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(RasterTileEdge, "raster.tile_edge",
         "A raster layer's tile edges.",
         "#FF9A2AC8", "#FF9A2AC8")
UI_COLOR(MaskPreviewLabel, "mask_preview.label",
         "The label while a mask is previewed.",
         "#E07010E6", "#E07010E6")
UI_COLOR(MaskPreviewText, "mask_preview.text",
         "Its words.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(CameraOnKey, "camera.on_key",
         "The camera's frame on a key (Lock Camera to View).",
         "#F2C82C", "#F2C82C")
UI_COLOR(CameraBetweenKeys, "camera.between_keys",
         "Between keys.",
         "#5FC94A", "#5FC94A")
UI_COLOR(CameraNoKeys, "camera.no_keys",
         "With no keys.",
         "#E0453F", "#E0453F")
UI_COLOR(CameraTextOnDark, "camera.text_on_dark",
         "The camera's name over a dark drawing.",
         "#C8C8C8", "#C8C8C8")
UI_COLOR(ModalText, "modal.text",
         "What a tool says while it works.",
         "#FFFFFF", "#FFFFFF")
/* Keyed fields and the last drawn colours (named 2026-12-16). */
UI_COLOR(FieldAnimated, "field.animated",
         "An animated field (green; its hover a little lighter).",
         "#477333", "readable(#477333, on {main.text}, 4.5)")
UI_COLOR(FieldAnimatedLit, "field.animated_lit",
         "A ticked animated checkbox, or the animated choice pressed.",
         "#5C9E42", "readable(#5C9E42, on {main.text}, 4.5)")
UI_COLOR(FieldKeyed, "field.keyed",
         "A field keyed on this frame (yellow).",
         "#8F8021", "readable(#8F8021, on {main.text}, 4.5)")
UI_COLOR(FieldKeyedLit, "field.keyed_lit",
         "A ticked keyed checkbox, or the keyed choice pressed.",
         "#CCB329", "readable(#CCB329, on {main.text}, 4.5)")
UI_COLOR(LayersDotHover, "layers.dot_hover",
         "A Layers editor dot under the pointer.",
         "#F0F0F0", "#F0F0F0")
UI_COLOR(TimelineTransformInfo, "timeline.transform_info",
         "What a move of keys says while it goes.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(TimelinePlayheadText, "timeline.playhead_text",
         "The frame number on the playhead.",
         "#FFFFFF", "#FFFFFF")
UI_COLOR(IconDocument, "icon.document",
         "The document's icons (Properties' tab, the Scene).",
         "#CCCCCC", "#CCCCCC")
UI_COLOR(IconFile, "icon.file",
         "The mark in Open Animate files' icon (the splash screen's Recent Files).",
         "readable(#B9E5D6, on {main.popup}, 3)", "readable(#B9E5D6, on {main.popup}, 3)")
UI_COLOR(SplashHeart, "splash.heart",
         "The heart beside Support Open Animate on the splash screen.",
         "readable(#EC5B8B, on {main.popup}, 3)", "readable(#EC5B8B, on {main.popup}, 3)")
UI_COLOR(SplashSeparator, "splash.separator",
         "The line above What's New on the splash screen.",
         "lightness({main.popup}, +7%)", "lightness({main.popup}, -9%)")
UI_COLOR(SplashVersion, "splash.version",
         "The version number in the splash screen's picture.",
         "#818A9D", "#818A9D")
/* Icon parts: the coloured parts of the toolbar's pictures, each worked out as a named colour, then made as colourful as Icon Saturation says and kept 3:1 from the toolbar's tile when Keep Parts Readable is on (named 2026-12-16; before, the pictures' own colours turned by hue). */
UI_COLOR(IconPartSelection, "icon.part.selection",
         "The dashed box in the selection tools' pictures.",
         "#CCA563", "#CCA563")
UI_COLOR(IconPartVector, "icon.part.vector",
         "The Vector tools' pictures (Draw, Fill Bucket, the erasers).",
         "hue(#ACD2C9, from #00D4A3, to {main.vector})", "hue(#ACD2C9, from #00D4A3, to {main.vector})")
UI_COLOR(IconPartSculpt, "icon.part.sculpt",
         "The Sculpt brushes' pictures on vector layers.",
         "hue(#85C9BB, from #00D4A3, to {main.vector})", "hue(#85C9BB, from #00D4A3, to {main.vector})")
UI_COLOR(IconPartMotionPath, "icon.part.motion_path",
         "The Motion Path tool's and brushes' pictures.",
         "#5CAEAE", "#5CAEAE")
UI_COLOR(IconPartMotionPathSoft, "icon.part.motion_path_soft",
         "The paler part of the Motion Path tool's picture.",
         "#97BABA", "#97BABA")
UI_COLOR(IconPartRaster, "icon.part.raster",
         "The Raster tools' pictures, turned with the Raster layer colour.",
         "hue(#D2ACB0, from #CC6670, to {main.raster})", "hue(#D2ACB0, from #CC6670, to {main.raster})")
UI_COLOR(IconPartRasterSculpt, "icon.part.raster_sculpt",
         "The Sculpt brushes' pictures on raster layers.",
         "hue(#D6969D, from #CC6670, to {main.raster})", "hue(#D6969D, from #CC6670, to {main.raster})")
UI_COLOR(IconPartAnnotate, "icon.part.annotate",
         "The Annotate tool's pictures.",
         "#B3D2E1", "#B3D2E1")
UI_COLOR(IconPartOnion, "icon.part.onion",
         "The ghosts in the timeline's Onion Skins button.",
         "#ACD2C9", "#ACD2C9")
UI_COLOR(IconPartBones, "icon.part.bones",
         "The Transform Bones picture, turned with the Bone Group colour.",
         "hue(#B9AEE0, from #B48CF2, to {main.bone})", "hue(#B9AEE0, from #B48CF2, to {main.bone})")
UI_COLOR(IconPartCursor, "icon.part.cursor",
         "The Cursor tool's red ring in the toolbar.",
         "#C14244", "#C14244")
UI_COLOR(IconPartCursorBright, "icon.part.cursor_bright",
         "The cursor's red ring on the canvas and its tool icon there.",
         "#D62D30", "#D62D30")
UI_COLOR(ToolbarBarVector, "toolbar.bar.vector",
         "The bar down the side of the Vector tools.",
         "hue(#5DB9A4, from #00D4A3, to {main.vector})", "hue(#5DB9A4, from #00D4A3, to {main.vector})")
UI_COLOR(ToolbarBarRaster, "toolbar.bar.raster",
         "The bar down the side of the Raster tools.",
         "hue(#B95D66, from #CC6670, to {main.raster})", "hue(#B95D66, from #CC6670, to {main.raster})")
UI_COLOR(ToolbarBarBone, "toolbar.bar.bone",
         "The bar down the side of the Bone tools.",
         "hue(#7B5DB9, from #B48CF2, to {main.bone})", "hue(#7B5DB9, from #B48CF2, to {main.bone})")
