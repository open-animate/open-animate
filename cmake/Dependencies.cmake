# Third-party libraries, fetched at configure time and pinned to exact tags.

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# --- SDL3: window, input, pen tablets ---------------------------------------
FetchContent_Declare(SDL3
  GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG release-3.4.16
  GIT_SHALLOW TRUE
)
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)

# --- Dear ImGui (docking branch): UI toolkit ---------------------------------
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.92.9-docking
  GIT_SHALLOW TRUE
)

# --- FreeType: the interface's fonts (sharp at every weight; a variable font's own weights) ------------------
FetchContent_Declare(freetype
  GIT_REPOSITORY https://github.com/freetype/freetype.git
  GIT_TAG VER-2-13-3
  GIT_SHALLOW TRUE
)
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)

# --- pybind11: embedded Python and the `oanim` module --------------------------
FetchContent_Declare(pybind11
  GIT_REPOSITORY https://github.com/pybind/pybind11.git
  GIT_TAG v3.0.4
  GIT_SHALLOW TRUE
)

# --- earcut: triangulates concave fills -----------------------------------------
# Header only; SOURCE_SUBDIR points nowhere so its own tests aren't built.
FetchContent_Declare(earcut
  GIT_REPOSITORY https://github.com/mapbox/earcut.hpp.git
  GIT_TAG v3.2.3
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR do-not-build
)

# --- miniz: zip archives (.oanim files are zips) -----------------------------------
FetchContent_Declare(miniz
  GIT_REPOSITORY https://github.com/richgel999/miniz.git
  GIT_TAG 3.1.1
  GIT_SHALLOW TRUE
)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)

# --- nlohmann/json: the document inside a .oanim file ----------------------------
# Header only, used from single_include; SOURCE_SUBDIR points nowhere so nothing is built.
FetchContent_Declare(json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.12.0
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR do-not-build
)

# --- Clipper2: polygon booleans and offsets (the Merge modifier) --------------------------
FetchContent_Declare(Clipper2
  GIT_REPOSITORY https://github.com/AngusJohnson/Clipper2.git
  GIT_TAG Clipper2_1.5.4
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR CPP
)
set(CLIPPER2_UTILS OFF CACHE BOOL "" FORCE)
set(CLIPPER2_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CLIPPER2_TESTS OFF CACHE BOOL "" FORCE)
set(CLIPPER2_USINGZ "OFF" CACHE STRING "" FORCE)

# --- QR Code generator: the QR code Draw on iPad shows ---------------------------------------
# One C++ file, built with the app (CMakeLists.txt); SOURCE_SUBDIR points nowhere so nothing else is.
FetchContent_Declare(qrcodegen
  GIT_REPOSITORY https://github.com/nayuki/QR-Code-generator.git
  GIT_TAG v1.8.0
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR do-not-build
)

# --- NanoSVG: reads and draws the interface's icons (scripts/icons/*.svg) at the size shown --------
# Header only, used from src; SOURCE_SUBDIR points nowhere so nothing is built. No releases: pinned to a commit.
FetchContent_Declare(nanosvg
  GIT_REPOSITORY https://github.com/memononen/nanosvg.git
  GIT_TAG 239e102ec2c691f2902e20ace2ed36ee4a35cfe6
  SOURCE_SUBDIR do-not-build
)

# The Python installation to embed. On Windows its DLL is copied next to the executable; on Linux and the Mac the
# system's (Homebrew's) is used, which knows its own folders (empty here), unless another's root is given.
if(WIN32)
  set(_oanim_python_root "C:/Python314")
else()
  set(_oanim_python_root "")
endif()
set(OANIM_PYTHON_ROOT "${_oanim_python_root}" CACHE PATH "Root of the Python installation to embed")
if(OANIM_PYTHON_ROOT)
  set(Python_ROOT_DIR ${OANIM_PYTHON_ROOT})
endif()
if(APPLE)
  # Libraries as they are named, not whatever program left a framework of that name on the computer (OpenGL, which is
  # only a framework, is found all the same).
  set(CMAKE_FIND_FRAMEWORK LAST)
  # Homebrew's folder, of which a Mac's compiler knows nothing.
  find_program(OANIM_BREW brew PATHS /opt/homebrew/bin)
  if(OANIM_BREW)
    execute_process(COMMAND ${OANIM_BREW} --prefix OUTPUT_VARIABLE OANIM_BREW_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE)
    list(APPEND CMAKE_PREFIX_PATH "${OANIM_BREW_PREFIX}")
    if(NOT OANIM_PYTHON_ROOT)
      set(Python_ROOT_DIR "${OANIM_BREW_PREFIX}/opt/python@3.14/Frameworks/Python.framework/Versions/3.14")
    endif()
  endif()
endif()
find_package(Python 3.14 EXACT REQUIRED COMPONENTS Interpreter Development.Embed)
set(PYBIND11_FINDPYTHON ON)

FetchContent_MakeAvailable(SDL3 imgui pybind11 earcut miniz json Clipper2 qrcodegen nanosvg)

if(WIN32)
  FetchContent_MakeAvailable(freetype)
else()
  # The system's libraries (Homebrew's on a Mac). FreeType too: HarfBuzz and Fontconfig use it, and two in one program would clash.
  find_package(PkgConfig REQUIRED)
  # libGL, which every desktop has (libOpenGL is a package of its own, often left out).
  set(OpenGL_GL_PREFERENCE LEGACY)
  find_package(OpenGL REQUIRED)
  find_package(Threads REQUIRED)
  find_package(Freetype REQUIRED)
  add_library(freetype INTERFACE)
  target_link_libraries(freetype INTERFACE Freetype::Freetype)
  pkg_check_modules(OANIM_FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
  pkg_check_modules(OANIM_TEXT REQUIRED IMPORTED_TARGET harfbuzz fribidi fontconfig)
endif()

# SDL3.dll ships with the app: its error messages and its symbols' place name SDL's own files, not the folder of the
# computer it was built on (tools/package_windows.py refuses a file that does).
if(MSVC)
  file(TO_NATIVE_PATH "${sdl3_SOURCE_DIR}/" OANIM_SDL_TRIM)
  target_compile_options(SDL3-shared PRIVATE "/d1trimfile:${OANIM_SDL_TRIM}")
  target_link_options(SDL3-shared PRIVATE /PDBALTPATH:%_PDB%)
endif()

# Number fields: Shift while dragging is precise (a tenth of the speed). ImGui makes
# Shift ten times faster and has no setting for it, so its fetched copy is changed here (the same
# every configure; Alt stays a hundredth).
set(_oanim_widgets "${imgui_SOURCE_DIR}/imgui_widgets.cpp")
file(READ "${_oanim_widgets}" _oanim_text)
set(_oanim_fast "if (g.IO.KeyShift && !(flags & ImGuiSliderFlags_NoSpeedTweaks))\n            adjust_delta *= 10.0f;")
set(_oanim_precise "if (g.IO.KeyShift && !(flags & ImGuiSliderFlags_NoSpeedTweaks))\n            adjust_delta *= 1.0f / 10.0f; // Open Animate: Shift is precise")
string(FIND "${_oanim_text}" "${_oanim_fast}" _oanim_at)
if(NOT _oanim_at EQUAL -1)
  string(REPLACE "${_oanim_fast}" "${_oanim_precise}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_widgets}" "${_oanim_text}")
elseif(NOT _oanim_text MATCHES "Open Animate: Shift is precise")
  message(WARNING "ImGui's drag code changed: Shift no longer made precise")
endif()

# A text shadow (black at half the text's opacity, a pixel under it). ImGui
# draws text plainly, so every text it draws gets a copy under it here, when the app turns it on
# (GOAnimTextShadowAlpha, set by theme_apply). Light text only: under dark text it smudges.
set(_oanim_draw "${imgui_SOURCE_DIR}/imgui_draw.cpp")
file(READ "${_oanim_draw}" _oanim_text)
# Each piece on one line, so the match doesn't hang on the fetched file's line ends. "begin:" is
# RenderText's first line, the only label of that name in the file.
set(_oanim_def "void ImFont::RenderText(ImDrawList* draw_list,")
set(_oanim_vars "float GOAnimTextShadowAlpha = 0.0f, GOAnimTextShadowOffset = 1.0f; // Open Animate: text shadow\n${_oanim_def}")
set(_oanim_label "\nbegin:")
set(_oanim_shadow "\n    if (GOAnimTextShadowAlpha > 0.0f) { const unsigned int a = (col >> IM_COL32_A_SHIFT) & 0xFF, light = ((col >> IM_COL32_R_SHIFT) & 0xFF) + ((col >> IM_COL32_G_SHIFT) & 0xFF) + ((col >> IM_COL32_B_SHIFT) & 0xFF); if (a > 0 && light > 3 * 128) { const float alpha = GOAnimTextShadowAlpha; GOAnimTextShadowAlpha = 0.0f; RenderText(draw_list, size, ImVec2(pos.x, pos.y + GOAnimTextShadowOffset), (ImU32)((float)a * alpha) << IM_COL32_A_SHIFT, clip_rect, text_begin, text_end, wrap_width, flags); GOAnimTextShadowAlpha = alpha; } }\nbegin:")
string(FIND "${_oanim_text}" "${_oanim_def}" _oanim_at)
# Found by the variable, so a copy patched under an older note isn't patched twice.
string(FIND "${_oanim_text}" "float GOAnimTextShadowAlpha = 0.0f" _oanim_done)
if(NOT _oanim_at EQUAL -1 AND _oanim_done EQUAL -1)
  string(REPLACE "${_oanim_def}" "${_oanim_vars}" _oanim_text "${_oanim_text}")
  string(REPLACE "${_oanim_label}" "${_oanim_shadow}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_draw}" "${_oanim_text}")
elseif(_oanim_done EQUAL -1)
  message(WARNING "ImGui's text drawing changed: no text shadow")
endif()

# The app's round arrows (scripts/icons/arrow_*.svg) in place of ImGui's sharp triangles:
# combo boxes, submenus, arrow buttons and tree nodes all draw theirs through RenderArrow, which asks
# GOAnimRenderArrow first (set by theme_apply) and draws its own triangle only when that says no.
file(READ "${_oanim_draw}" _oanim_text)
set(_oanim_arrow_def "void ImGui::RenderArrow(ImDrawList* draw_list, ImVec2 pos, ImU32 col, ImGuiDir dir, float scale)")
set(_oanim_arrow_new "bool (*GOAnimRenderArrow)(ImDrawList*, ImVec2, ImU32, int, float) = nullptr; // Open Animate: round arrows\nstatic void OAnimRenderArrowImGui(ImDrawList* draw_list, ImVec2 pos, ImU32 col, ImGuiDir dir, float scale);\nvoid ImGui::RenderArrow(ImDrawList* draw_list, ImVec2 pos, ImU32 col, ImGuiDir dir, float scale) { if (GOAnimRenderArrow == nullptr || !GOAnimRenderArrow(draw_list, pos, col, (int)dir, scale)) OAnimRenderArrowImGui(draw_list, pos, col, dir, scale); }\nstatic void OAnimRenderArrowImGui(ImDrawList* draw_list, ImVec2 pos, ImU32 col, ImGuiDir dir, float scale)")
string(FIND "${_oanim_text}" "${_oanim_arrow_def}" _oanim_at)
string(FIND "${_oanim_text}" "Open Animate: round arrows" _oanim_done)
if(NOT _oanim_at EQUAL -1 AND _oanim_done EQUAL -1)
  string(REPLACE "${_oanim_arrow_def}" "${_oanim_arrow_new}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_draw}" "${_oanim_text}")
elseif(_oanim_done EQUAL -1)
  message(WARNING "ImGui's arrow drawing changed: sharp arrows")
endif()

# The app's x sign (scripts/icons/remove.svg) on ImGui's own close buttons (windows, docked tabs): CloseButton asks
# GOAnimRenderCross (set by theme_apply) first and draws its own two lines only when that says no.
file(READ "${_oanim_widgets}" _oanim_text)
set(_oanim_cross_old "    window->DrawList->AddLine(cross_center + ImVec2(+cross_extent, +cross_extent), cross_center + ImVec2(-cross_extent, -cross_extent), cross_col, cross_thickness);\n    window->DrawList->AddLine(cross_center + ImVec2(+cross_extent, -cross_extent), cross_center + ImVec2(-cross_extent, +cross_extent), cross_col, cross_thickness);")
set(_oanim_cross_new "    if (GOAnimRenderCross == nullptr || !GOAnimRenderCross(window->DrawList, cross_center, cross_col, cross_extent)) { // Open Animate: x icon\n${_oanim_cross_old}\n    }")
set(_oanim_cross_def "bool ImGui::CloseButton(ImGuiID id, const ImVec2& pos)")
string(FIND "${_oanim_text}" "${_oanim_cross_old}" _oanim_at)
string(FIND "${_oanim_text}" "Open Animate: x icon" _oanim_done)
if(NOT _oanim_at EQUAL -1 AND _oanim_done EQUAL -1)
  string(REPLACE "${_oanim_cross_old}" "${_oanim_cross_new}" _oanim_text "${_oanim_text}")
  string(REPLACE "${_oanim_cross_def}" "bool (*GOAnimRenderCross)(ImDrawList*, ImVec2, ImU32, float) = nullptr;\n${_oanim_cross_def}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_widgets}" "${_oanim_text}")
elseif(_oanim_done EQUAL -1)
  message(WARNING "ImGui's close button changed: plain x")
endif()

# Floating windows are round (style.WindowRounding, UI_WINDOW_ROUNDING) but docked areas aren't: ImGui gives a docked
# window the style's rounding and rounds the corners it shares with its host, the whole app's corners included. Here a
# docked window takes its host's rounding instead: square in the main window, round in a floating group of areas.
set(_oanim_imgui "${imgui_SOURCE_DIR}/imgui.cpp")
file(READ "${_oanim_imgui}" _oanim_text)
# One line each, so the match doesn't hang on the fetched file's line ends: the new test goes in front of the old one.
set(_oanim_round_old "else if (window->RootWindowDockTree->ViewportOwned)")
set(_oanim_round_new "else if (window->DockIsActive && window->DockNode != NULL && window->DockNode->HostWindow != NULL && !window->RootWindowDockTree->ViewportOwned) window->WindowRounding = window->DockNode->HostWindow->WindowRounding; /* Open Animate: docked as host */ ${_oanim_round_old}")
string(FIND "${_oanim_text}" "${_oanim_round_old}" _oanim_at)
string(FIND "${_oanim_text}" "Open Animate: docked as host" _oanim_done)
if(NOT _oanim_at EQUAL -1 AND _oanim_done EQUAL -1)
  string(REPLACE "${_oanim_round_old}" "${_oanim_round_new}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_imgui}" "${_oanim_text}")
elseif(_oanim_done EQUAL -1)
  message(WARNING "ImGui's window rounding changed: docked areas may have round corners")
endif()

# Tooltips round as menus do (style.PopupRounding): ImGui gives them the windows' rounding, since they aren't popups.
# Its own patch, so a copy patched before this one still gets it.
set(_oanim_tip_old "else if (window->RootWindowDockTree->ViewportOwned)")
set(_oanim_tip_new "else if (flags & ImGuiWindowFlags_Tooltip) window->WindowRounding = style.PopupRounding; /* Open Animate: tooltips as menus */ ${_oanim_tip_old}")
string(FIND "${_oanim_text}" "${_oanim_tip_old}" _oanim_at)
string(FIND "${_oanim_text}" "Open Animate: tooltips as menus" _oanim_done)
if(NOT _oanim_at EQUAL -1 AND _oanim_done EQUAL -1)
  string(REPLACE "${_oanim_tip_old}" "${_oanim_tip_new}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_imgui}" "${_oanim_text}")
elseif(_oanim_done EQUAL -1)
  message(WARNING "ImGui's window rounding changed: tooltips as round as windows")
endif()

# Check marks (ticked boxes, menu items) as the app's check icon (scripts/icons/check.svg): RenderCheckMark asks
# GOAnimRenderCheck (set by theme_apply) first and draws its own three-point line only when that says no.
file(READ "${_oanim_draw}" _oanim_text)
set(_oanim_check_old "void ImGui::RenderCheckMark(ImDrawList* draw_list, ImVec2 pos, ImU32 col, float sz)\n{\n")
set(_oanim_check_new "bool (*GOAnimRenderCheck)(ImDrawList*, ImVec2, ImU32, float) = nullptr; // Open Animate: check icon\nvoid ImGui::RenderCheckMark(ImDrawList* draw_list, ImVec2 pos, ImU32 col, float sz)\n{\n    if (GOAnimRenderCheck != nullptr && GOAnimRenderCheck(draw_list, pos, col, sz))\n        return;\n")
string(FIND "${_oanim_text}" "${_oanim_check_old}" _oanim_at)
string(FIND "${_oanim_text}" "Open Animate: check icon" _oanim_done)
if(NOT _oanim_at EQUAL -1 AND _oanim_done EQUAL -1)
  string(REPLACE "${_oanim_check_old}" "${_oanim_check_new}" _oanim_text "${_oanim_text}")
  file(WRITE "${_oanim_draw}" "${_oanim_text}")
elseif(_oanim_done EQUAL -1)
  message(WARNING "ImGui's check mark changed: plain check marks")
endif()

# The theme's Font Weight: every glyph ImGui rasterizes made heavier or lighter by GOAnimFontWeight (pixels its strokes
# grow on each side at the font's own size, set by theme_apply; below 0 they shrink), and spaced by as much, so any
# font has every weight. Its bitmap is laid out with room to grow, then widened (or narrowed) one axis at a time.
file(READ "${_oanim_draw}" _oanim_text)
set(_oanim_weight_fn [==[float GOAnimFontWeight = 0.0f; // Open Animate: font weight
// How far (pixels, at this baked size) a glyph's strokes grow on each side.
static float OAnimGlyphBold(const ImFontConfig* src, const ImFontBaked* baked)
{
    IM_UNUSED(src);
    const float ref = baked->OwnerFont->Sources[0]->SizePixels;
    return ref > 0.0f ? GOAnimFontWeight * baked->Size / ref : GOAnimFontWeight;
}
// A glyph's coverage grown (rx, ry above 0) or shrunk (below 0) by that many of its pixels across and down: the
// most (or least) within the whole pixels, then part of the way to the next.
static void OAnimGlyphWeight(unsigned char* p, int w, int h, float rx, float ry)
{
    ImVector<unsigned char> was;
    for (int axis = 0; axis < 2; axis++)
    {
        const float r = axis == 0 ? rx : ry;
        if (r == 0.0f)
            continue;
        const bool grow = r > 0.0f;
        const int whole = (int)ImFabs(r);
        const float part = ImFabs(r) - (float)whole;
        was.resize(w * h);
        memcpy(was.Data, p, (size_t)(w * h));
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                int near_ = was[y * w + x], far_ = near_;
                for (int d = 1; d <= whole + 1; d++)
                    for (int s = -1; s <= 1; s += 2)
                    {
                        const int nx = axis == 0 ? x + s * d : x, ny = axis == 1 ? y + s * d : y;
                        const int v = (nx >= 0 && nx < w && ny >= 0 && ny < h) ? was[ny * w + nx] : 0;
                        if (d <= whole)
                            near_ = grow ? ImMax(near_, v) : ImMin(near_, v);
                        far_ = grow ? ImMax(far_, v) : ImMin(far_, v);
                    }
                p[y * w + x] = (unsigned char)((float)near_ + (float)(far_ - near_) * part + 0.5f);
            }
    }
}
static bool ImGui_ImplStbTrueType_FontBakedLoadGlyph(]==])
set(_oanim_wo1 "static bool ImGui_ImplStbTrueType_FontBakedLoadGlyph(")
set(_oanim_wn1 "${_oanim_weight_fn}")
set(_oanim_wo2 "        *out_advance_x = advance * scale_for_layout;")
set(_oanim_wn2 "        *out_advance_x = advance * scale_for_layout + 2.0f * OAnimGlyphBold(src, baked);")
set(_oanim_wo3 "    out_glyph->AdvanceX = advance * scale_for_layout;")
set(_oanim_wn3 "    out_glyph->AdvanceX = advance * scale_for_layout + 2.0f * OAnimGlyphBold(src, baked);")
set(_oanim_wo4 "        const int w = (x1 - x0 + oversample_h - 1);")
set(_oanim_wn4 "        const float oa_bold = OAnimGlyphBold(src, baked) * rasterizer_density; const int oa_px = (int)ImCeil(ImMax(0.0f, oa_bold) * oversample_h), oa_py = (int)ImCeil(ImMax(0.0f, oa_bold) * oversample_v);\n        const int w = (x1 - x0 + oversample_h - 1) + 2 * oa_px;")
set(_oanim_wo5 "        const int h = (y1 - y0 + oversample_v - 1);")
set(_oanim_wn5 "        const int h = (y1 - y0 + oversample_v - 1) + 2 * oa_py;")
set(_oanim_wo6 "stbtt_MakeGlyphBitmapSubpixelPrefilter(&bd_font_data->FontInfo, bitmap_pixels, w, h, w,")
set(_oanim_wn6 "stbtt_MakeGlyphBitmapSubpixelPrefilter(&bd_font_data->FontInfo, bitmap_pixels + oa_py * w + oa_px, w - 2 * oa_px, h - 2 * oa_py, w,")
set(_oanim_wo7 "            scale_for_raster_x, scale_for_raster_y, 0, 0, oversample_h, oversample_v, &sub_x, &sub_y, glyph_index);")
set(_oanim_wn7 "            scale_for_raster_x, scale_for_raster_y, 0, 0, oversample_h, oversample_v, &sub_x, &sub_y, glyph_index);\n        OAnimGlyphWeight(bitmap_pixels, w, h, oa_bold * oversample_h, oa_bold * oversample_v);")
set(_oanim_wo8 "        float recip_v = 1.0f / (oversample_v * rasterizer_density);")
set(_oanim_wn8 "        float recip_v = 1.0f / (oversample_v * rasterizer_density);\n        font_off_x += OAnimGlyphBold(src, baked) - oa_px * recip_h; font_off_y -= oa_py * recip_v;")
string(FIND "${_oanim_text}" "Open Animate: font weight" _oanim_done)
if(_oanim_done EQUAL -1)
  set(_oanim_all_found TRUE)
  foreach(_oanim_i RANGE 1 8)
    string(FIND "${_oanim_text}" "${_oanim_wo${_oanim_i}}" _oanim_at)
    if(_oanim_at EQUAL -1)
      set(_oanim_all_found FALSE)
    endif()
  endforeach()
  if(_oanim_all_found)
    foreach(_oanim_i RANGE 1 8)
      string(REPLACE "${_oanim_wo${_oanim_i}}" "${_oanim_wn${_oanim_i}}" _oanim_text "${_oanim_text}")
    endforeach()
    file(WRITE "${_oanim_draw}" "${_oanim_text}")
  else()
    message(WARNING "ImGui's glyph rasterizing changed: no font weight")
  endif()
endif()

# The theme's Letter Spacing: every glyph's advance (where the next letter starts) moved by GOAnimLetterSpacing
# (pixels at the font's own size; below 0 closer). After the font weight's patch, whose advance lines it extends.
file(READ "${_oanim_draw}" _oanim_text)
set(_oanim_so1 "static float OAnimGlyphBold(")
set(_oanim_sn1 "float GOAnimLetterSpacing = 0.0f; // Open Animate: letter spacing\nstatic float OAnimGlyphSpacing(const ImFontBaked* baked) { const float ref = baked->OwnerFont->Sources[0]->SizePixels; return ref > 0.0f ? GOAnimLetterSpacing * baked->Size / ref : GOAnimLetterSpacing; }\nstatic float OAnimGlyphBold(")
set(_oanim_so2 "        *out_advance_x = advance * scale_for_layout + 2.0f * OAnimGlyphBold(src, baked);")
set(_oanim_sn2 "        *out_advance_x = advance * scale_for_layout + 2.0f * OAnimGlyphBold(src, baked) + OAnimGlyphSpacing(baked);")
set(_oanim_so3 "    out_glyph->AdvanceX = advance * scale_for_layout + 2.0f * OAnimGlyphBold(src, baked);")
set(_oanim_sn3 "    out_glyph->AdvanceX = advance * scale_for_layout + 2.0f * OAnimGlyphBold(src, baked) + OAnimGlyphSpacing(baked);")
string(FIND "${_oanim_text}" "Open Animate: letter spacing" _oanim_done)
if(_oanim_done EQUAL -1)
  set(_oanim_all_found TRUE)
  foreach(_oanim_i RANGE 1 3)
    string(FIND "${_oanim_text}" "${_oanim_so${_oanim_i}}" _oanim_at)
    if(_oanim_at EQUAL -1)
      set(_oanim_all_found FALSE)
    endif()
  endforeach()
  if(_oanim_all_found)
    foreach(_oanim_i RANGE 1 3)
      string(REPLACE "${_oanim_so${_oanim_i}}" "${_oanim_sn${_oanim_i}}" _oanim_text "${_oanim_text}")
    endforeach()
    file(WRITE "${_oanim_draw}" "${_oanim_text}")
  else()
    message(WARNING "ImGui's glyph advance changed: no letter spacing")
  endif()
endif()

# The theme's Font Weight and Letter Spacing through FreeType, which loads the interface's fonts. A variable font
# with a weight axis is set to the theme's weight on it (GOAnimFontWeightValue, 100-900), past the axis' ends made
# heavier or lighter as any other font is: its outline grown or shrunk before it becomes pixels (FT_Outline_Embolden,
# GOAnimFontWeight pixels a side at the font's own size), so its edges stay as sharp as the plain font's, and moved
# right by the growth with its advance widened by both sides. Every advance then moved by GOAnimLetterSpacing.
set(_oanim_ft "${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp")
file(READ "${_oanim_ft}" _oanim_text)
set(_oanim_fo1 "    ImFontBaked*                    BakedLastActivated;")
set(_oanim_fn1 "    ImFontBaked*                    BakedLastActivated;\n    int OAnimWeight, OAnimAxis, OAnimAxes; float OAnimMin, OAnimMax; // Open Animate: font weight")
set(_oanim_fo2 "bool ImGui_ImplFreeType_FontSrcData::InitFont(")
set(_oanim_fn2 [==[#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
extern float GOAnimFontWeight;
extern float GOAnimLetterSpacing;
int GOAnimFontWeightValue = 400;
static float OAnimBakedScale(const ImFontBaked* baked) { const float ref = baked->OwnerFont->Sources[0]->SizePixels; return ref > 0.0f ? baked->Size / ref : 1.0f; }
static void OAnimWeightInit(FT_Library lib, ImGui_ImplFreeType_FontSrcData* d)
{
    d->OAnimWeight = -1; d->OAnimAxis = -1; d->OAnimAxes = 0;
    FT_MM_Var* mm = nullptr;
    if (!FT_HAS_MULTIPLE_MASTERS(d->FtFace) || FT_Get_MM_Var(d->FtFace, &mm) != 0)
        return;
    for (FT_UInt i = 0; i < mm->num_axis; i++)
        if (mm->axis[i].tag == FT_MAKE_TAG('w', 'g', 'h', 't') && mm->num_axis <= 16)
        {
            d->OAnimAxis = (int)i; d->OAnimAxes = (int)mm->num_axis;
            d->OAnimMin = mm->axis[i].minimum / 65536.0f; d->OAnimMax = mm->axis[i].maximum / 65536.0f;
        }
    FT_Done_MM_Var(lib, mm);
}
static void OAnimWeightApply(ImGui_ImplFreeType_FontSrcData* d)
{
    if (d->OAnimAxis < 0 || d->OAnimWeight == GOAnimFontWeightValue)
        return;
    FT_Fixed coords[16];
    if (FT_Get_Var_Design_Coordinates(d->FtFace, (FT_UInt)d->OAnimAxes, coords) != 0)
        return;
    coords[d->OAnimAxis] = (FT_Fixed)(ImClamp((float)GOAnimFontWeightValue, d->OAnimMin, d->OAnimMax) * 65536.0f);
    FT_Set_Var_Design_Coordinates(d->FtFace, (FT_UInt)d->OAnimAxes, coords);
    d->OAnimWeight = GOAnimFontWeightValue;
}
static float OAnimEmboldenPixels(const ImGui_ImplFreeType_FontSrcData* d)
{
    if (d->OAnimAxis < 0)
        return GOAnimFontWeight;
    const float w = (float)GOAnimFontWeightValue;
    return (w - ImClamp(w, d->OAnimMin, d->OAnimMax)) / 300.0f * 0.3f;
}
bool OAnimFontWeightAxis(ImFont* font, float* min, float* max)
{
    if (font == nullptr || font->Sources.Size == 0 || font->Sources[0]->FontLoaderData == nullptr)
        return false;
    const ImGui_ImplFreeType_FontSrcData* d = (const ImGui_ImplFreeType_FontSrcData*)font->Sources[0]->FontLoaderData;
    if (d->OAnimAxis < 0)
        return false;
    *min = d->OAnimMin; *max = d->OAnimMax;
    return true;
}
bool ImGui_ImplFreeType_FontSrcData::InitFont(]==])
set(_oanim_fo3 "    UserFlags = (ImGuiFreeTypeLoaderFlags)(src->FontLoaderFlags | extra_font_loader_flags);")
set(_oanim_fn3 "    OAnimWeightInit(ft_library, this);\n    UserFlags = (ImGuiFreeTypeLoaderFlags)(src->FontLoaderFlags | extra_font_loader_flags);")
set(_oanim_fo4 "    FT_New_Size(bd_font_data->FtFace, &bd_baked_data->FtSize);")
set(_oanim_fn4 "    OAnimWeightApply(bd_font_data);\n    FT_New_Size(bd_font_data->FtFace, &bd_baked_data->FtSize);")
set(_oanim_fo5 "    FT_Error error = FT_Load_Glyph(src_data->FtFace, glyph_index, src_data->LoadFlags);")
set(_oanim_fn5 "    OAnimWeightApply(src_data);\n    FT_Error error = FT_Load_Glyph(src_data->FtFace, glyph_index, src_data->LoadFlags);")
set(_oanim_fo6 "    const float advance_x = (slot->advance.x / FT_SCALEFACTOR) / rasterizer_density;")
set(_oanim_fn6 [==[    const float oa_bold = OAnimEmboldenPixels(bd_font_data) * OAnimBakedScale(baked) * rasterizer_density;
    if (oa_bold != 0.0f && slot->format == FT_GLYPH_FORMAT_OUTLINE)
    {
        const FT_Pos oa_grow = (FT_Pos)(oa_bold * 2.0f * 64.0f);
        FT_Outline_Embolden(&slot->outline, oa_grow);
        FT_Outline_Translate(&slot->outline, oa_grow / 2, 0);
        slot->advance.x += oa_grow;
    }
    const float advance_x = (slot->advance.x / FT_SCALEFACTOR) / rasterizer_density + GOAnimLetterSpacing * OAnimBakedScale(baked);]==])
string(FIND "${_oanim_text}" "Open Animate: font weight" _oanim_done)
if(_oanim_done EQUAL -1)
  set(_oanim_all_found TRUE)
  foreach(_oanim_i RANGE 1 6)
    string(FIND "${_oanim_text}" "${_oanim_fo${_oanim_i}}" _oanim_at)
    if(_oanim_at EQUAL -1)
      set(_oanim_all_found FALSE)
    endif()
  endforeach()
  if(_oanim_all_found)
    foreach(_oanim_i RANGE 1 6)
      string(REPLACE "${_oanim_fo${_oanim_i}}" "${_oanim_fn${_oanim_i}}" _oanim_text "${_oanim_text}")
    endforeach()
    file(WRITE "${_oanim_ft}" "${_oanim_text}")
  else()
    message(WARNING "ImGui's FreeType loader changed: no font weight or letter spacing")
  endif()
endif()

# Glyph gamma: every glyph's coverage raised by GOAnimGlyphGamma as it is copied into the atlas (OAnimGamma).
# Subpixel Anti-Aliasing: with GOAnimSubpixel on, FreeType makes each glyph with a coverage for the red, green and
# blue thirds of every pixel (FT_RENDER_MODE_LCD, its default filter against colour fringes), kept in the atlas as
# colour (each third's coverage over the most of them) and that most as alpha, so a glyph read as usual still draws as
# a grey one. The OpenGL backend then blends text from the atlas per colour (dual-source blending: each of the screen
# pixel's thirds covered by its own amount); everything else blends as before.
file(READ "${_oanim_ft}" _oanim_text)
set(_oanim_po1 "bool ImGui_ImplFreeType_FontSrcData::InitFont(")
set(_oanim_pn1 [==[#include FT_LCD_FILTER_H
bool GOAnimSubpixel = false; // Open Animate: subpixel
// Each pixel's coverage raised by a gamma (1.43, as is widely recommended), so a letter's
// partly covered edge pixels read as firmly as the eye expects; 1 leaves coverage as FreeType made it.
float GOAnimGlyphGamma = 1.43f;
static uint8_t OAnimGamma(uint8_t c)
{
    static float made = -1.0f;
    static uint8_t table[256];
    if (made != GOAnimGlyphGamma)
    {
        for (int i = 0; i < 256; i++)
            table[i] = (uint8_t)ImMin(255.0f, powf(i / 255.0f, 1.0f / ImMax(GOAnimGlyphGamma, 0.01f)) * 255.0f + 0.5f);
        made = GOAnimGlyphGamma;
    }
    return table[c];
}
static void OAnimBlitLcd(const FT_Bitmap* b, uint32_t* dst, int w)
{
    for (uint32_t y = 0; y < b->rows; y++)
        for (int x = 0; x < w; x++)
        {
            const uint8_t* r = b->buffer + y * b->pitch + x * 3;
            const uint8_t s[3] = { OAnimGamma(r[0]), OAnimGamma(r[1]), OAnimGamma(r[2]) };
            const unsigned most = ImMax(ImMax(s[0], s[1]), s[2]);
            const auto part = [&](unsigned c) { return most ? (c * 255 + most / 2) / most : 0u; };
            dst[y * w + x] = IM_COL32(part(s[0]), part(s[1]), part(s[2]), most);
        }
}
bool ImGui_ImplFreeType_FontSrcData::InitFont(]==])
set(_oanim_po2 "    FT_Add_Default_Modules(bd->Library);")
set(_oanim_pn2 "    FT_Add_Default_Modules(bd->Library);\n    FT_Library_SetLcdFilter(bd->Library, FT_LCD_FILTER_DEFAULT);")
set(_oanim_po3 "    FT_Render_Mode render_mode = (bd_font_data->UserFlags & ImGuiFreeTypeLoaderFlags_Monochrome) ? FT_RENDER_MODE_MONO : FT_RENDER_MODE_NORMAL;")
set(_oanim_pn3 "    FT_Render_Mode render_mode = (bd_font_data->UserFlags & ImGuiFreeTypeLoaderFlags_Monochrome) ? FT_RENDER_MODE_MONO : FT_RENDER_MODE_NORMAL;\n    if (GOAnimSubpixel && render_mode == FT_RENDER_MODE_NORMAL && slot->format == FT_GLYPH_FORMAT_OUTLINE)\n        render_mode = FT_RENDER_MODE_LCD;")
set(_oanim_po4 "    const int w = (int)ft_bitmap->width;")
set(_oanim_pn4 "    const int w = (int)ft_bitmap->width / (ft_bitmap->pixel_mode == FT_PIXEL_MODE_LCD ? 3 : 1);")
set(_oanim_po6 "                    dst[x] = IM_COL32(255, 255, 255, src[x]);")
set(_oanim_pn6 "                    dst[x] = IM_COL32(255, 255, 255, OAnimGamma(src[x]));")
set(_oanim_po5 "        ImGui_ImplFreeType_BlitGlyph(ft_bitmap, temp_buffer, w);")
set(_oanim_pn5 "        if (ft_bitmap->pixel_mode == FT_PIXEL_MODE_LCD)\n            OAnimBlitLcd(ft_bitmap, temp_buffer, w);\n        else\n            ImGui_ImplFreeType_BlitGlyph(ft_bitmap, temp_buffer, w);")
string(FIND "${_oanim_text}" "Open Animate: subpixel" _oanim_done)
if(_oanim_done EQUAL -1)
  set(_oanim_all_found TRUE)
  foreach(_oanim_i RANGE 1 6)
    string(FIND "${_oanim_text}" "${_oanim_po${_oanim_i}}" _oanim_at)
    if(_oanim_at EQUAL -1)
      set(_oanim_all_found FALSE)
    endif()
  endforeach()
  if(_oanim_all_found)
    foreach(_oanim_i RANGE 1 6)
      string(REPLACE "${_oanim_po${_oanim_i}}" "${_oanim_pn${_oanim_i}}" _oanim_text "${_oanim_text}")
    endforeach()
    file(WRITE "${_oanim_ft}" "${_oanim_text}")
  else()
    message(WARNING "ImGui's FreeType loader changed: no subpixel anti-aliasing")
  endif()
endif()
set(_oanim_gl "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp")
file(READ "${_oanim_gl}" _oanim_text)
set(_oanim_qo1 "static void ImGui_ImplOpenGL3_SetupRenderState(ImDrawData* draw_data, ImGui_ImplOpenGL3_RenderState* render_state, int fb_width, int fb_height, GLuint vertex_array_object)\n{")
set(_oanim_qn1 "extern bool GOAnimSubpixel; // Open Animate: subpixel blend\nstatic GLint GOAnimLcdLocation = -1;\nstatic void ImGui_ImplOpenGL3_SetupRenderState(ImDrawData* draw_data, ImGui_ImplOpenGL3_RenderState* render_state, int fb_width, int fb_height, GLuint vertex_array_object)\n{")
set(_oanim_qo2 [==[    const GLchar* fragment_shader_glsl_130 =
        "uniform sampler2D Texture;\n"
        "in vec2 Frag_UV;\n"
        "in vec4 Frag_Color;\n"
        "out vec4 Out_Color;\n"
        "void main()\n"
        "{\n"
        "    Out_Color = Frag_Color * texture(Texture, Frag_UV.st);\n"
        "}\n";]==])
set(_oanim_qn2 [==[    const GLchar* fragment_shader_glsl_130 =
        "uniform sampler2D Texture;\n"
        "uniform int OAnimLcd;\n"
        "in vec2 Frag_UV;\n"
        "in vec4 Frag_Color;\n"
        "layout (location = 0, index = 0) out vec4 Out_Color;\n"
        "layout (location = 0, index = 1) out vec4 Out_Blend;\n"
        "void main()\n"
        "{\n"
        "    vec4 t = texture(Texture, Frag_UV.st);\n"
        "    if (OAnimLcd != 0) { vec3 c = t.rgb * t.a * Frag_Color.a; Out_Color = vec4(Frag_Color.rgb * c, max(c.r, max(c.g, c.b))); Out_Blend = vec4(c, 1.0); }\n"
        "    else { Out_Color = Frag_Color * t; Out_Blend = vec4(Out_Color.a); }\n"
        "}\n";]==])
set(_oanim_qo3 "    bd->AttribLocationTex = glGetUniformLocation(bd->ShaderHandle, \"Texture\");")
set(_oanim_qn3 "    bd->AttribLocationTex = glGetUniformLocation(bd->ShaderHandle, \"Texture\");\n    GOAnimLcdLocation = glGetUniformLocation(bd->ShaderHandle, \"OAnimLcd\");")
set(_oanim_qo4 "                GL_CALL(glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t)pcmd->GetTexID()));")
set(_oanim_qn4 [==[                GL_CALL(glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t)pcmd->GetTexID()));
                {
                    const bool oa_lcd = GOAnimSubpixel && GOAnimLcdLocation >= 0 && pcmd->GetTexID() == ImGui::GetIO().Fonts->TexRef.GetTexID();
                    glUniform1i(GOAnimLcdLocation, oa_lcd ? 1 : 0);
                    if (oa_lcd)
                        glBlendFuncSeparate(GL_ONE, 0x88FA /* GL_ONE_MINUS_SRC1_COLOR */, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    else
                        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                }]==])
string(FIND "${_oanim_text}" "Open Animate: subpixel blend" _oanim_done)
if(_oanim_done EQUAL -1)
  set(_oanim_all_found TRUE)
  foreach(_oanim_i RANGE 1 4)
    string(FIND "${_oanim_text}" "${_oanim_qo${_oanim_i}}" _oanim_at)
    if(_oanim_at EQUAL -1)
      set(_oanim_all_found FALSE)
    endif()
  endforeach()
  if(_oanim_all_found)
    foreach(_oanim_i RANGE 1 4)
      string(REPLACE "${_oanim_qo${_oanim_i}}" "${_oanim_qn${_oanim_i}}" _oanim_text "${_oanim_text}")
    endforeach()
    file(WRITE "${_oanim_gl}" "${_oanim_text}")
  else()
    message(WARNING "ImGui's OpenGL backend changed: no subpixel anti-aliasing")
  endif()
endif()
# Subpixel text's blend set for that text alone: set for every draw, it undid the blend a callback had set for the
# picture after it (a premultiplied one, as the viewport's, came out too dark wherever it was see-through). The usual
# blend is put back at the first thing after such text, a draw or a callback.
set(_oanim_bo1 "static GLint GOAnimLcdLocation = -1;\n")
set(_oanim_bn1 "static GLint GOAnimLcdLocation = -1;\nstatic bool GOAnimLcdOn = false; // Open Animate: blend for text alone\n")
set(_oanim_bo2 "                    pcmd->UserCallback(draw_list, pcmd);")
set(_oanim_bn2 [==[                {
                    if (GOAnimLcdOn)
                        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    GOAnimLcdOn = false;
                    pcmd->UserCallback(draw_list, pcmd);
                }]==])
set(_oanim_bo3 "                    else\n                        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);\n                }")
set(_oanim_bn3 "                    else if (GOAnimLcdOn)\n                        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);\n                    GOAnimLcdOn = oa_lcd;\n                }")
file(READ "${_oanim_gl}" _oanim_text)
string(FIND "${_oanim_text}" "Open Animate: blend for text alone" _oanim_done)
string(FIND "${_oanim_text}" "Open Animate: subpixel blend" _oanim_at)
if(_oanim_done EQUAL -1 AND NOT _oanim_at EQUAL -1)
  set(_oanim_all_found TRUE)
  foreach(_oanim_i RANGE 1 3)
    string(FIND "${_oanim_text}" "${_oanim_bo${_oanim_i}}" _oanim_at)
    if(_oanim_at EQUAL -1)
      set(_oanim_all_found FALSE)
    endif()
  endforeach()
  if(_oanim_all_found)
    foreach(_oanim_i RANGE 1 3)
      string(REPLACE "${_oanim_bo${_oanim_i}}" "${_oanim_bn${_oanim_i}}" _oanim_text "${_oanim_text}")
    endforeach()
    file(WRITE "${_oanim_gl}" "${_oanim_text}")
  else()
    message(WARNING "ImGui's OpenGL backend changed: see-through pictures drawn too dark")
  endif()
endif()

# ImGui has no CMake build of its own; compile the core plus the SDL3 and OpenGL 3 backends.
add_library(oanim_imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_demo.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
  ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
  ${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp
)
target_include_directories(oanim_imgui PUBLIC
  ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp ${imgui_SOURCE_DIR}/misc/freetype)
# FreeType loads the fonts; stb_truetype stays built for the font weight and spacing globals its patches define.
# Characters are 32 bits wide: in 16, an emoji typed or pasted into a field came out as U+FFFD.
target_compile_definitions(oanim_imgui PUBLIC IMGUI_ENABLE_FREETYPE IMGUI_ENABLE_STB_TRUETYPE IMGUI_USE_WCHAR32)
target_link_libraries(oanim_imgui PUBLIC SDL3::SDL3 freetype)
