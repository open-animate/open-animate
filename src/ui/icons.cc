#include "ui/icons.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <tuple>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_video.h>
#include <nlohmann/json.hpp>

#include "imgui_internal.h"

#include "assets/asset_library.hh"
#include "python/py_runtime.hh"

/* The text shadow's drop (ImGui's text drawing, patched in cmake/Dependencies.cmake), the icons' shadow's too. */
extern float GOAnimTextShadowOffset;

/* NanoSVG is someone else's code, compiled here: not held to /W4. */
#pragma warning(push, 0)
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include <cstdio>
#include <cstring>
#include "nanosvg.h"
#include "nanosvgrast.h"
#include "ui/color_rules.hh"
#include "ui/colour_sample.hh"
#include "ui/ui_colors.hh"
#pragma warning(pop)

namespace oanim {

namespace {

struct ImageDelete {
  void operator()(NSVGimage *image) const { nsvgDelete(image); }
};
using ImagePtr = std::unique_ptr<NSVGimage, ImageDelete>;

/* Each icon read once (null when there is no such file or it can't be read). */
NSVGimage *icon_image(const std::string &name)
{
  static std::map<std::string, ImagePtr> images;
  auto it = images.find(name);
  if (it == images.end()) {
    ImagePtr image;
    std::ifstream file(python::scripts_dir() / "icons" / (name + ".svg"), std::ios::binary);
    if (file) {
      std::stringstream text;
      text << file.rdbuf();
      std::string svg = text.str();
      image.reset(nsvgParse(svg.data(), "px", 96.0f));
      if (image && (image->width <= 0.0f || !image->shapes)) {
        image.reset();
      }
    }
    it = images.emplace(name, std::move(image)).first;
  }
  return it->second.get();
}

bool paint_black(const NSVGpaint &paint)
{
  return paint.type == NSVG_PAINT_COLOR && (paint.color & 0x00ffffffu) == 0;
}

/* A shape drawn in black cuts out: its fill, or its line when it has no fill. */
bool shape_cuts(const NSVGshape &shape)
{
  return shape.fill.type == NSVG_PAINT_NONE ? paint_black(shape.stroke) : paint_black(shape.fill);
}

/* The icon's coverage at `w` by `h` pixels: shape by shape, so black shapes take away what is under them
 * (NanoSVG would paint them black). */
std::vector<float> icon_coverage(NSVGimage &image, int w, int h)
{
  static NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
  std::vector<float> cover(size_t(w) * size_t(h), 0.0f);
  std::vector<unsigned char> shape_rgba(cover.size() * 4);
  const float scale = float(h) / image.height;
  NSVGshape *all = image.shapes;
  for (NSVGshape *shape = all; shape; shape = shape->next) {
    NSVGshape *next = shape->next;
    shape->next = nullptr;
    image.shapes = shape;
    nsvgRasterize(rasterizer, &image, 0.0f, 0.0f, scale, shape_rgba.data(), w, h, w * 4);
    shape->next = next;
    const bool cuts = shape_cuts(*shape);
    for (size_t i = 0; i < cover.size(); i++) {
      const float a = float(shape_rgba[i * 4 + 3]) / 255.0f;
      cover[i] = cuts ? cover[i] * (1.0f - a) : a + cover[i] * (1.0f - a);
    }
  }
  image.shapes = all;
  return cover;
}

/* How wide the icon is drawn `h` pixels tall, in whole pixels (most are square; a wide key is wider). */
int icon_width(const NSVGimage &image, int h)
{
  return std::max(1, int(std::lround(float(h) * image.width / std::max(image.height, 1e-3f))));
}

/* How many of the screen's pixels a unit of the interface is where the window drawn now is: 1, or more where windows
 * are measured in points (a Mac's sharp display). What ImGui makes the text there at, so icons are as sharp. */
float icon_density()
{
  const float density = GImGui ? GImGui->FontRasterizerDensity : 1.0f;
  return density > 0.0f ? density : 1.0f;
}

/* `at` moved onto the screen's nearest whole pixel. */
ImVec2 icon_place(ImVec2 at, float density)
{
  return ImVec2(std::round(at.x * density) / density, std::round(at.y * density) / density);
}

/* The largest an icon's texture is made, in pixels. */
constexpr int ICON_TEXTURE_MAX = 2048;

/* The icon's texture `px` pixels tall: white, its shape in the alpha, so drawing it tints it. */
GLuint icon_texture(const std::string &name, int px)
{
  static std::map<std::pair<std::string, int>, GLuint> textures;
  const auto key = std::make_pair(name, px);
  if (const auto it = textures.find(key); it != textures.end()) {
    return it->second;
  }
  GLuint texture = 0;
  if (NSVGimage *image = icon_image(name); image && px > 0 && px <= ICON_TEXTURE_MAX) {
    const int w = icon_width(*image, px);
    const std::vector<float> cover = icon_coverage(*image, w, px);
    std::vector<uint8_t> rgba(cover.size() * 4, 255);
    for (size_t i = 0; i < cover.size(); i++) {
      rgba[i * 4 + 3] = uint8_t(std::lround(std::clamp(cover[i], 0.0f, 1.0f) * 255.0f));
    }
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, px, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  textures.emplace(key, texture);
  return texture;
}

/* ---- Layered full-colour icons ---- */

std::string read_text(const std::filesystem::path &path)
{
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return {};
  }
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

/* A layered icon's lines (export.js writes one layer, mask or the defs a line). */
struct LayeredIcon {
  std::string head;  /* the <svg ...> tag */
  std::string defs;  /* the <defs> line, or empty */
  std::map<std::string, std::string> masks;
  struct Layer {
    bool mono = false;
    uint8_t rgb[3] = {255, 255, 255};
    std::string mask;
    std::string body;
  };
  std::vector<Layer> layers;
};

std::string attr_value(const std::string &tag, const char *name)
{
  const std::string key = std::string(" ") + name + "=\"";
  const size_t at = tag.find(key);
  if (at == std::string::npos) {
    return {};
  }
  const size_t from = at + key.size(), to = tag.find('"', from);
  return to == std::string::npos ? std::string() : tag.substr(from, to - from);
}

const LayeredIcon *layered_icon(const std::string &name)
{
  static std::map<std::string, std::unique_ptr<LayeredIcon>> icons;
  auto it = icons.find(name);
  if (it != icons.end()) {
    return it->second.get();
  }
  std::unique_ptr<LayeredIcon> icon;
  const std::string text = read_text(python::scripts_dir() / "icons" / (name + ".svg"));
  if (!text.empty()) {
    icon = std::make_unique<LayeredIcon>();
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line.rfind("<svg", 0) == 0) {
        icon->head = line;
      }
      else if (line.rfind("<defs>", 0) == 0) {
        icon->defs = line;
      }
      else if (line.rfind("<mask id=\"", 0) == 0) {
        const size_t open_end = line.find('>');
        const size_t close = line.rfind("</mask>");
        if (open_end != std::string::npos && close != std::string::npos && close > open_end) {
          icon->masks[attr_value(line.substr(0, open_end), "id")] = line.substr(open_end + 1, close - open_end - 1);
        }
      }
      else if (line.rfind("<g data-layer=\"", 0) == 0) {
        const size_t open_end = line.find('>');
        const size_t close = line.rfind("</g>");
        if (open_end == std::string::npos || close == std::string::npos || close <= open_end) {
          continue;
        }
        const std::string tag = line.substr(0, open_end);
        LayeredIcon::Layer layer;
        layer.mono = attr_value(tag, "data-layer") == "mono";
        const std::string hex = attr_value(tag, "data-mono");
        if (hex.size() == 7 && hex[0] == '#') {
          for (int k = 0; k < 3; k++) {
            layer.rgb[k] = uint8_t(std::stoi(hex.substr(size_t(1 + 2 * k), 2), nullptr, 16));
          }
        }
        layer.mask = attr_value(tag, "data-mask");
        layer.body = line.substr(open_end + 1, close - open_end - 1);
        icon->layers.push_back(std::move(layer));
      }
    }
    if (icon->head.empty()) {
      icon.reset();
    }
  }
  return icons.emplace(name, std::move(icon)).first->second.get();
}

/* The colours the toolbar's pictures are drawn with (#rrggbb in their SVGs) and the named colour each part is now. */
struct IconPart {
  unsigned int drawn;
  UiColor color;
};
constexpr IconPart ICON_PARTS[] = {
    {0xCCA563, UiColor::IconPartSelection},    {0xACD2C9, UiColor::IconPartVector},
    {0x85C9B9, UiColor::IconPartSculpt},       {0x5CA8AE, UiColor::IconPartMotionPath},
    {0x97B1BA, UiColor::IconPartMotionPathSoft}, {0xD2ACB0, UiColor::IconPartRaster},
    {0xD6969C, UiColor::IconPartRasterSculpt}, {0xB3D2E1, UiColor::IconPartAnnotate},
    {0xB9AEE0, UiColor::IconPartBones},        {0xC14244, UiColor::IconPartCursor},
    {0xD62D30, UiColor::IconPartCursorBright}, {0xCA4646, UiColor::WeightHot},
    {0x52BE52, UiColor::WeightMid},            {0x465ECA, UiColor::WeightCold}};

const IconPart *icon_part(unsigned int drawn)
{
  for (const IconPart &part : ICON_PARTS) {
    if (part.drawn == (drawn & 0xFFFFFF)) {
      return &part;
    }
  }
  return nullptr;
}

}  // namespace

unsigned int icon_part_shown(unsigned int rgb, bool on_accent, std::vector<int> *r_parts)
{
  rgb &= 0xFFFFFF;
  /* Greys and white are the picture's main part: the toolbar's Icon (Picked) laid on by how white they are. */
  if (((rgb >> 16) & 0xff) == ((rgb >> 8) & 0xff) && ((rgb >> 8) & 0xff) == (rgb & 0xff)) {
    if (r_parts && rgb >= 0xC0C0C0) {
      r_parts->push_back(ICON_PART_MAIN);
    }
    return theme_icon_white(rgb, on_accent ? IconTint::ToolbarPicked : IconTint::Toolbar);
  }
  const IconPart *part = icon_part(rgb);
  if (!part) {
    return rgb;
  }
  if (r_parts) {
    r_parts->push_back(int(part->color));
  }
  return icon_part_color_shown(part->color, on_accent);
}

unsigned int icon_part_color_shown(UiColor part, bool on_accent)
{
  const ThemeColors &t = preferences().theme;
  if (on_accent && t.parts_on_accent == PARTS_FOLLOW_ON_ACCENT) {
    return ui_rgb(UiColor::ToolbarIconPicked);
  }
  RuleColor c{ui_rgb(part), 255};
  /* The Motion Path tool's parts turn with the motion path colour too, as far as it is from its default. */
  if (part == UiColor::IconPartMotionPath || part == UiColor::IconPartMotionPathSoft) {
    c = color_hue_turn(c, OverlayColors().path, preferences().path_color & 0xFFFFFF);
  }
  if (t.icon_saturation != 100.0f) {
    c = color_saturation(c, std::max(t.icon_saturation, 0.0f) / 100.0f);
  }
  /* Kept 3:1 from the toolbar's tile (WCAG 2's for icons); on the picked tool's tile kept as they are. */
  if (!on_accent && t.parts_readable) {
    c = color_readable(c, ui_rgb(UiColor::ToolbarTile), 3.0f);
  }
  return c.rgb;
}

namespace {

/* `svg` with every colour (#rrggbb) as icon_part_shown has it. */
std::string parts_themed(std::string svg, bool on_accent, std::vector<int> *r_parts)
{
  const auto hex = [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  };
  for (size_t i = 0; i + 7 <= svg.size(); i++) {
    if (svg[i] != '#' || (i + 7 < svg.size() && hex(svg[i + 7]))) {
      continue;
    }
    bool six = true;
    for (size_t k = 1; k <= 6; k++) {
      six = six && hex(svg[i + k]);
    }
    if (!six) {
      continue;
    }
    const unsigned int was = unsigned(std::stoul(svg.substr(i + 1, 6), nullptr, 16));
    const unsigned int now = icon_part_shown(was, on_accent, r_parts);
    if (now != was) {
      char text[8];
      std::snprintf(text, sizeof(text), "#%06x", now);
      svg.replace(i, 7, text);
    }
    i += 6;
  }
  return svg;
}

/* One picture of a layered icon's: its <svg> head and `defs` (its own, coloured) round `body`, `w` by `h` pixels, straight (not
 * premultiplied) RGBA. */
std::vector<unsigned char> layered_picture(const LayeredIcon &icon, const std::string &defs, const std::string &body,
                                          int w, int h)
{
  static NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
  std::vector<unsigned char> rgba(size_t(w) * size_t(h) * 4, 0);
  std::string svg = icon.head + defs + "<g>" + body + "</g></svg>";
  ImagePtr image(nsvgParse(svg.data(), "px", 96.0f));
  if (image && image->height > 0.0f) {
    nsvgRasterize(rasterizer, image.get(), 0.0f, 0.0f, float(h) / image->height, rgba.data(), w, h, w * 4);
  }
  return rgba;
}

/* Each layered icon texture's colour on the whole (0xRRGGBB, what it covers averaged), for its shadow. */
std::map<GLuint, unsigned int> &layered_colour()
{
  static std::map<GLuint, unsigned int> colour;
  return colour;
}

/* Halos made, by the icon's texture, the halo's width and how much darker its own colours are (-1: white, to be
 * tinted): the halo's texture, `r` wider than the icon all round. */
std::map<std::tuple<GLuint, int, int>, GLuint> &icon_halos()
{
  static std::map<std::tuple<GLuint, int, int>, GLuint> halos;
  return halos;
}

/* Lets go of the halos made from `texture`, which is being deleted (its name may be given to another). */
void icon_halos_forget(GLuint texture)
{
  auto &halos = icon_halos();
  for (auto it = halos.begin(); it != halos.end();) {
    if (std::get<0>(it->first) == texture) {
      if (it->second) {
        glDeleteTextures(1, &it->second);
      }
      it = halos.erase(it);
    }
    else {
      ++it;
    }
  }
}

/* The halo of the icon in `texture` (`w` by `h`): its coverage moved `r` pixels each of the eight ways and laid over
 * itself, `r` pixels wider all round, made from the texture's own pixels. White so drawing it tints it; or, with
 * `darker` 0-100, each pixel the colour of the icon's pixels it spreads from, that much darker (a rim in each part's
 * own colour). */
GLuint icon_halo(GLuint texture, int w, int h, int r, int darker = -1)
{
  auto &halos = icon_halos();
  const auto key = std::make_tuple(texture, r, darker);
  if (const auto it = halos.find(key); it != halos.end()) {
    return it->second;
  }
  GLuint halo = 0;
  if (texture && w > 0 && h > 0 && r > 0) {
    std::vector<uint8_t> src(size_t(w) * size_t(h) * 4);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, src.data());
    const int hw = w + 2 * r, hh = h + 2 * r;
    std::vector<uint8_t> rgba(size_t(hw) * size_t(hh) * 4, 255);
    for (int y = 0; y < hh; y++) {
      for (int x = 0; x < hw; x++) {
        /* The copies laid over each other: what shows through them all is what none covers. */
        /* Each rim pixel one shape's colour, never two mixed: that of the most covering pixel it spreads from. */
        float through = 1.0f;
        const uint8_t *most = nullptr;
        for (const auto &way : UI_ICON_HALO_WAYS) {
          const int sx = x - r - way[0] * r, sy = y - r - way[1] * r;
          if (sx >= 0 && sy >= 0 && sx < w && sy < h) {
            const uint8_t *s = &src[(size_t(sy) * size_t(w) + size_t(sx)) * 4];
            through *= 1.0f - float(s[3]) / 255.0f;
            if (s[3] > 0 && (!most || s[3] > most[3])) {
              most = s;
            }
          }
        }
        uint8_t *d = &rgba[(size_t(y) * size_t(hw) + size_t(x)) * 4];
        d[3] = uint8_t(std::lround((1.0f - through) * 255.0f));
        if (darker >= 0 && most) {
          unsigned int c = unsigned(most[0]) << 16 | unsigned(most[1]) << 8 | most[2];
          c = theme_rim_darker(c, float(darker));
          d[0] = uint8_t(c >> 16);
          d[1] = uint8_t(c >> 8);
          d[2] = uint8_t(c);
        }
      }
    }
    glGenTextures(1, &halo);
    glBindTexture(GL_TEXTURE_2D, halo);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, hw, hh, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  halos.emplace(key, halo);
  return halo;
}

thread_local IconOn g_icon_on = IconOn::Plain;
/* What the icons drawn now sit on, 0xRRGGBB, or -1 for what the window says (IconBackScope). */
thread_local long long g_icon_back = -1;

/* What an icon drawn now sits on, for its shadow: what an IconBackScope says (a picked row's own shade of the
 * Accent Color); else the Accent Color on something picked; a pop-up's or menu bar's own colour; else a panel. */
unsigned int icon_back(bool on_accent)
{
  if (g_icon_back >= 0) {
    return unsigned(g_icon_back) & 0xFFFFFF;
  }
  if (on_accent) {
    return theme_accent_rgb() & 0xFFFFFF;
  }
  const ImGuiContext *g = GImGui;
  if (g && g->CurrentWindow) {
    const ImGuiWindow *w = g->CurrentWindow;
    if (w->DC.NavLayerCurrent == ImGuiNavLayer_Menu) {
      return preferences().theme.bar & 0xFFFFFF;
    }
    for (; w; w = w->ParentWindow) {
      if (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) {
        return preferences().theme.popup & 0xFFFFFF;
      }
      if (!(w->Flags & ImGuiWindowFlags_ChildWindow)) {
        break;
      }
    }
  }
  return preferences().theme.panel & 0xFFFFFF;
}

/* The halo's colour: Icon Rim. */
ImU32 icon_rim(float alpha)
{
  const unsigned int c = ui_rgb(UiColor::IconRim);
  return IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff,
                  int(std::lround(std::clamp(alpha, 0.0f, 1.0f) * theme_icon_rim_share() * 255.0f)));
}

/* Each layered icon texture's white parts' colour (0xRRGGBB), -1 when it has none: judged for its rim too. */
std::map<GLuint, int> &layered_main()
{
  static std::map<GLuint, int> main;
  return main;
}

/* The named colours each layered icon texture's parts are drawn in, for Find Colours Under Pointer. */
std::map<GLuint, std::vector<int>> &layered_parts()
{
  static std::map<GLuint, std::vector<int>> parts;
  return parts;
}

/* What the layered icons' pictures are drawn from: every part's colour and setting, the toolbar's Icon and tile. */
unsigned long long layered_theme_key()
{
  const ThemeColors &t = preferences().theme;
  unsigned long long key = preferences().path_color;
  const auto add = [&key](unsigned long long v) { key = key * 1000003ull ^ v; };
  for (const IconPart &part : ICON_PARTS) {
    add(ui_rgb(part.color));
  }
  for (const UiColor c : {UiColor::ToolbarIcon, UiColor::ToolbarIconPicked, UiColor::ToolbarTile}) {
    add(ui_rgb(c));
  }
  add(unsigned(std::lround(t.icon_saturation * 100.0f)));
  add(t.parts_readable ? 1u : 0u);
  add(unsigned(t.parts_on_accent));
  return key;
}

void layered_texture_delete(GLuint texture)
{
  if (texture) {
    icon_halos_forget(texture);
    layered_colour().erase(texture);
    layered_main().erase(texture);
    layered_parts().erase(texture);
    glDeleteTextures(1, &texture);
  }
}

/* How many themes' pictures are kept, so going back to a theme just used doesn't make them again. */
constexpr size_t LAYERED_THEMES_KEPT = 4;

/* `on_accent`: on the picked tool's tile (its white parts in Toolbar Icon Picked, its parts as Parts on Accent says).
 * Made again when what it is drawn from changes, and kept per theme. */
GLuint layered_texture(const std::string &name, int w, int h, bool on_accent)
{
  using Key = std::tuple<std::string, int, int, bool>;
  static std::vector<std::pair<unsigned long long, std::map<Key, GLuint>>> themes;
  const unsigned long long theme = layered_theme_key();
  auto found = std::find_if(themes.begin(), themes.end(), [theme](const auto &e) { return e.first == theme; });
  if (found == themes.end()) {
    if (themes.size() >= LAYERED_THEMES_KEPT) {
      for (const auto &[k, t] : themes.front().second) {
        layered_texture_delete(t);
      }
      themes.erase(themes.begin());
    }
    themes.emplace_back(theme, std::map<Key, GLuint>());
    found = themes.end() - 1;
  }
  else if (found != themes.end() - 1) {
    /* the newest at the back */
    std::rotate(found, found + 1, themes.end());
    found = themes.end() - 1;
  }
  std::map<Key, GLuint> &textures = found->second;
  const Key key(name, w, h, on_accent);
  if (const auto it = textures.find(key); it != textures.end()) {
    return it->second;
  }
  GLuint texture = 0;
  unsigned int colour = 0;
  int main = -1;
  std::vector<int> parts;
  const LayeredIcon *icon = layered_icon(name);
  if (icon && w > 0 && h > 0 && w <= ICON_TEXTURE_MAX && h <= ICON_TEXTURE_MAX) {
    const size_t n = size_t(w) * size_t(h);
    /* the gradients' colours are parts too */
    const std::string defs = parts_themed(icon->defs, on_accent, &parts);
    /* premultiplied while the layers are laid on, straightened at the end */
    std::vector<float> acc(n * 4, 0.0f);
    for (const LayeredIcon::Layer &layer : icon->layers) {
      std::vector<unsigned char> pic =
          layered_picture(*icon, defs, layer.mono ? layer.body : parts_themed(layer.body, on_accent, &parts), w, h);
      unsigned int tint = 0;
      if (layer.mono) {
        tint = icon_part_shown(unsigned(layer.rgb[0]) << 16 | unsigned(layer.rgb[1]) << 8 | layer.rgb[2], on_accent,
                               &parts);
      }
      std::vector<unsigned char> mask;
      if (!layer.mask.empty()) {
        const auto m = icon->masks.find(layer.mask);
        mask = layered_picture(*icon, defs, m == icon->masks.end() ? std::string() : m->second, w, h);
      }
      for (size_t i = 0; i < n; i++) {
        const unsigned char *p = &pic[i * 4];
        float r, g, b, a = float(p[3]) / 255.0f;
        if (layer.mono) {
          /* as the mockup tints them: the picture's coverage, its brightness times its alpha */
          a *= float(std::max({p[0], p[1], p[2]})) / 255.0f;
          r = float((tint >> 16) & 0xff) / 255.0f;
          g = float((tint >> 8) & 0xff) / 255.0f;
          b = float(tint & 0xff) / 255.0f;
        }
        else {
          r = p[0] / 255.0f;
          g = p[1] / 255.0f;
          b = p[2] / 255.0f;
        }
        if (!mask.empty()) {
          const unsigned char *q = &mask[i * 4];
          a *= (0.2125f * q[0] + 0.7154f * q[1] + 0.0721f * q[2]) / 255.0f * (q[3] / 255.0f);
        }
        float *d = &acc[i * 4];
        d[0] = r * a + d[0] * (1.0f - a);
        d[1] = g * a + d[1] * (1.0f - a);
        d[2] = b * a + d[2] * (1.0f - a);
        d[3] = a + d[3] * (1.0f - a);
      }
    }
    std::vector<uint8_t> rgba(n * 4);
    for (size_t i = 0; i < n; i++) {
      const float a = acc[i * 4 + 3];
      for (int k = 0; k < 3; k++) {
        rgba[i * 4 + size_t(k)] = uint8_t(std::lround(std::clamp(a > 0.0f ? acc[i * 4 + size_t(k)] / a : 0.0f, 0.0f, 1.0f) * 255.0f));
      }
      rgba[i * 4 + 3] = uint8_t(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
    }
    double sum[3] = {0.0, 0.0, 0.0}, covered = 0.0;
    for (size_t i = 0; i < n; i++) {
      const double a = rgba[i * 4 + 3] / 255.0;
      for (int k = 0; k < 3; k++) {
        sum[k] += a * rgba[i * 4 + size_t(k)];
      }
      covered += a;
    }
    for (int k = 0; k < 3; k++) {
      colour = colour << 8 | unsigned(covered > 0.0 ? std::lround(sum[k] / covered) : 0);
    }
    /* A picture with white parts is judged by them for its rim as well: they are what goes missing on a light tile,
     * however dark its coloured parts make it on the whole. */
    if (std::find(parts.begin(), parts.end(), ICON_PART_MAIN) != parts.end()) {
      main = int(icon_part_shown(0xFFFFFF, on_accent));
    }
    parts.erase(std::remove(parts.begin(), parts.end(), ICON_PART_MAIN), parts.end());
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  if (texture) {
    layered_colour()[texture] = colour;
    layered_main()[texture] = main;
    std::sort(parts.begin(), parts.end());
    parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
    layered_parts()[texture] = std::move(parts);
  }
  textures.emplace(key, texture);
  return texture;
}

/* The icon's rim, under it, as wide as the text's shadow is deep: its halo in Icon Rim; or with Rim Colour Own
 * Colour, in the icon's colour darker (`mono_rgb`, a one-colour icon's tint) or each of its pixels' own (-1, a
 * picture of several colours), at Icon Rim's strength. The texture is `w` by `h` pixels, `density` to a unit. */
void icon_shadow_draw(ImDrawList *dl, GLuint texture, ImVec2 at, int w, int h, float density, float alpha,
                      int mono_rgb = -1)
{
  const ThemeColors &t = preferences().theme;
  const bool own = t.icon_rim_colour == RIM_OWN_DARKER;
  const int darker = int(std::lround(theme_icon_rim_darker()));
  const int r = int(std::lround(std::max(1.0f, ::GOAnimTextShadowOffset) * density));
  const GLuint halo = icon_halo(texture, w, h, r, own && mono_rgb < 0 ? darker : -1);
  if (!halo) {
    return;
  }
  ImU32 tint = icon_rim(alpha);
  if (own) {
    const unsigned int c = mono_rgb < 0 ? 0xFFFFFFu : theme_rim_darker(unsigned(mono_rgb), float(darker));
    /* solid: Icon Rim's strength is already in how much darker it is */
    const int a = int(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
    tint = IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, a);
  }
  const float rf = float(r) / density;
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(halo))), ImVec2(at.x - rf, at.y - rf),
               ImVec2(at.x + float(w) / density + rf, at.y + float(h) / density + rf), ImVec2(0, 0), ImVec2(1, 1),
               tint);
}

}  // namespace

ImU32 ui_icon_ink(ImU32 col, bool on_accent)
{
  const unsigned int c = theme_icon_white((col & 0xff) << 16 | (col & 0xff00) | ((col >> 16) & 0xff),
                                          on_accent ? IconTint::Accent : IconTint::Plain);
  return IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, (col >> IM_COL32_A_SHIFT) & 0xff);
}

bool ui_icon_halo(ImU32 col, bool on_accent, ImU32 *rim, float *r)
{
  const unsigned int icon = (col & 0xff) << 16 | (col & 0xff00) | ((col >> 16) & 0xff);
  const unsigned int back = icon_back(on_accent);
  if (!theme_icon_shadowed(icon, back)) {
    return false;
  }
  /* The rim laid on the background, opaque: Icon Rim at the shadow's share, or the icon's own colour darker. */
  const unsigned int c = theme_icon_rim_on(icon, back, float((col >> IM_COL32_A_SHIFT) & 0xff) / 255.0f);
  *rim = IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, 255);
  *r = std::round(std::max(1.0f, ::GOAnimTextShadowOffset));
  return true;
}

IconOnScope::IconOnScope(IconOn on) : was_(g_icon_on)
{
  g_icon_on = on;
}

IconOnScope::~IconOnScope()
{
  g_icon_on = was_;
}

IconBackScope::IconBackScope(unsigned int rgb) : was_(g_icon_back)
{
  g_icon_back = rgb & 0xFFFFFF;
}

IconBackScope::~IconBackScope()
{
  g_icon_back = was_;
}

/* Whether a picture needs its rim on `back`: by its colour, or by its white parts'. */
static bool layered_shadowed(GLuint texture, unsigned int back)
{
  const int main = layered_main()[texture];
  return theme_icon_shadowed(layered_colour()[texture], back) || (main >= 0 && theme_icon_shadowed(unsigned(main), back));
}

bool ui_icon_rim_shown(const char *name, int w, int h, unsigned int back, bool *r_shown)
{
  const GLuint texture = SDL_GL_GetCurrentContext() ? layered_texture(name, w, h, false) : 0;
  *r_shown = texture && layered_shadowed(texture, back);
  return texture != 0;
}

bool ui_icon_rim_pixels(const char *name, int w, int h, std::vector<unsigned int> *icon, std::vector<unsigned int> *rim)
{
  if (!SDL_GL_GetCurrentContext()) {
    return false;
  }
  const GLuint texture = layered_texture(name, w, h, false);
  const int r = int(std::lround(std::max(1.0f, ::GOAnimTextShadowOffset)));
  const GLuint halo = icon_halo(texture, w, h, r, int(std::lround(theme_icon_rim_darker())));
  if (!texture || !halo) {
    return false;
  }
  std::vector<uint8_t> pic(size_t(w) * size_t(h) * 4);
  std::vector<uint8_t> hal(size_t(w + 2 * r) * size_t(h + 2 * r) * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, texture);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic.data());
  glBindTexture(GL_TEXTURE_2D, halo);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, hal.data());
  const auto rgb = [](const uint8_t *p) { return unsigned(p[0]) << 16 | unsigned(p[1]) << 8 | p[2]; };
  for (int y = 0; y < h + 2 * r; y++) {
    for (int x = 0; x < w + 2 * r; x++) {
      const uint8_t *q = &hal[(size_t(y) * size_t(w + 2 * r) + size_t(x)) * 4];
      const int ix = x - r, iy = y - r;
      const bool inside = ix >= 0 && iy >= 0 && ix < w && iy < h;
      const uint8_t *p = inside ? &pic[(size_t(iy) * size_t(w) + size_t(ix)) * 4] : nullptr;
      if (p && p[3] >= 128) {
        icon->push_back(rgb(p));
      }
      else if (q[3] >= 128 && (!p || p[3] == 0)) {
        rim->push_back(rgb(q));
      }
    }
  }
  return true;
}

bool ui_icon_layered(ImDrawList *dl, const char *name, ImVec2 min, ImVec2 size, float alpha, bool on_accent)
{
  /* Pixel for pixel, as ui_icon_wide's. */
  const float density = icon_density();
  const int w = int(std::lround(std::round(size.x) * density)), h = int(std::lround(std::round(size.y) * density));
  const GLuint texture = layered_texture(name, w, h, on_accent);
  if (!texture) {
    return false;
  }
  const ImVec2 at = icon_place(min, density);
  const ImVec2 end(at.x + float(w) / density, at.y + float(h) / density);
  /* On the picked tool's tile, the accent; else what it was said to sit on (a tile under the pointer), or the toolbar's
   * tile. */
  const unsigned int tile = ui_col(UiColor::ToolbarTile);
  const unsigned int back = on_accent         ? theme_accent_rgb()
                            : g_icon_back >= 0 ? unsigned(g_icon_back) & 0xFFFFFF
                                               : (tile & 0xff) << 16 | (tile & 0xff00) | ((tile >> 16) & 0xff);
  const bool shadowed = layered_shadowed(texture, back);
  if (shadowed) {
    icon_shadow_draw(dl, texture, at, w, h, density, alpha);
  }
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), at, end, ImVec2(0, 0), ImVec2(1, 1),
               IM_COL32(255, 255, 255, int(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f))));
  /* A picture: what colours it, for Find Colours Under Pointer. */
  if (colour_sample_on()) {
    colour_sample_note(dl, at, end, int(on_accent ? UiColor::ToolbarIconPicked : UiColor::ToolbarIcon));
    for (const int part : layered_parts()[texture]) {
      colour_sample_note(dl, at, end, part);
    }
    if (shadowed) {
      colour_sample_note(dl, at, end, int(UiColor::IconRim));
    }
  }
  return true;
}

const ToolbarIcon *toolbar_icon(const std::string &key)
{
  static std::map<std::string, ToolbarIcon> index;
  static std::vector<std::unique_ptr<std::string>> names;
  static bool read = false;
  if (!read) {
    read = true;
    try {
      const nlohmann::json j = nlohmann::json::parse(read_text(python::scripts_dir() / "icons" / "toolbar" / "index.json"));
      for (auto it = j.begin(); it != j.end(); ++it) {
        names.push_back(std::make_unique<std::string>(it.value().value("file", "")));
        index[it.key()] = {names.back()->c_str(), it.value().value("w", 0.0f), it.value().value("h", 0.0f)};
      }
    }
    catch (const std::exception &) {
      index.clear();
    }
  }
  const auto it = index.find(key);
  return it == index.end() ? nullptr : &it->second;
}

float ui_icon_width(const char *name, float height)
{
  const NSVGimage *image = icon_image(name);
  const float density = icon_density();
  return image ? float(icon_width(*image, int(std::lround(std::round(height) * density)))) / density : 0.0f;
}

float ui_icon_wide(ImDrawList *dl, const char *name, ImVec2 min, float height, ImU32 col)
{
  /* Pixel for pixel: the texture is made at the size shown, in the screen's pixels, and put on whole ones. */
  const float density = icon_density();
  const int px = int(std::lround(std::round(height) * density));
  const GLuint texture = icon_texture(name, px);
  if (!texture) {
    return 0.0f;
  }
  const int wpx = icon_width(*icon_image(name), px);
  const float w = float(wpx) / density;
  const ImVec2 at = icon_place(min, density);
  const ImVec2 end(at.x + w, at.y + float(px) / density);
  ImU32 tint = col;
  /* Icon or Icon on Accent laid on its colour, and the Icon Shadow where it is hard to see on what it sits on
   * (icon_back); markers over the artwork as they are. */
  if (g_icon_on != IconOn::Canvas) {
    const bool accent = g_icon_on == IconOn::Accent;
    const unsigned int rgb = (col & 0xff) << 16 | (col & 0xff00) | ((col >> 16) & 0xff);
    const unsigned int c = theme_icon_white(rgb, accent ? IconTint::Accent : IconTint::Plain);
    tint = IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, (col >> IM_COL32_A_SHIFT) & 0xff);
    const bool shadowed = theme_icon_shadowed(c, icon_back(accent));
    if (shadowed) {
      icon_shadow_draw(dl, texture, at, wpx, px, density, float((col >> IM_COL32_A_SHIFT) & 0xff) / 255.0f, int(c));
    }
    /* A picture: what colours it, for Find Colours Under Pointer (the colour it was asked for, the icon colour it
     * is drawn in when that was a text colour, and its rim). */
    if (colour_sample_on()) {
      colour_sample_note(dl, at, end, colour_sample_source(col), col);
      if (c != rgb) {
        colour_sample_note(dl, at, end,
                           int(c == ui_rgb(UiColor::AreaIconOff) && c != ui_rgb(UiColor::Icon) ? UiColor::AreaIconOff
                               : accent                                                         ? UiColor::TextOnAccent
                                                                                                : UiColor::Icon));
      }
      if (shadowed) {
        colour_sample_note(dl, at, end, int(UiColor::IconRim));
      }
    }
  }
  /* A marker drawn in its own colour (a timeline key, a gradient's stop and its rim): the colour it was asked for,
   * which a picture's pixels can't say. */
  else if (colour_sample_on()) {
    colour_sample_note(dl, at, end, colour_sample_source(col), col);
  }
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), at, end, ImVec2(0, 0), ImVec2(1, 1), tint);
  return w;
}

std::vector<IconImageDrawn> ui_icon_images(const char *name, bool layered, ImVec2 min, float size, float density,
                                           unsigned int back)
{
  std::vector<IconImageDrawn> drawn;
  if (!SDL_GL_GetCurrentContext() || !GImGui) {
    return drawn;
  }
  const float was = GImGui->FontRasterizerDensity;
  GImGui->FontRasterizerDensity = density;
  ImDrawList dl(ImGui::GetDrawListSharedData());
  dl._ResetForNewFrame();
  dl.PushClipRectFullScreen();
  {
    const IconBackScope on(back);
    if (layered) {
      ui_icon_layered(&dl, name, min, ImVec2(size, size));
    }
    else {
      ui_icon(&dl, name, min, size, IM_COL32_WHITE);
    }
  }
  GImGui->FontRasterizerDensity = was;
  for (const ImDrawCmd &cmd : dl.CmdBuffer) {
    if (cmd.ElemCount != 6) {
      continue;
    }
    const ImDrawVert *corner = &dl.VtxBuffer[int(cmd.VtxOffset + dl.IdxBuffer[int(cmd.IdxOffset)])];
    IconImageDrawn image{corner[0].pos, corner[2].pos, 0, 0};
    glBindTexture(GL_TEXTURE_2D, GLuint(cmd.GetTexID()));
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &image.w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &image.h);
    drawn.push_back(image);
  }
  return drawn;
}

bool ui_icon(ImDrawList *dl, const char *name, ImVec2 min, float size, ImU32 col)
{
  return ui_icon_wide(dl, name, min, size, col) > 0.0f;
}

bool ui_icon_centered(ImDrawList *dl, const char *name, ImVec2 center, float size, ImU32 col)
{
  const float px = std::round(size);
  return ui_icon(dl, name, ImVec2(center.x - px * 0.5f, center.y - px * 0.5f), px, col);
}

}  // namespace oanim
