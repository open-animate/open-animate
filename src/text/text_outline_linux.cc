/* Text laid out and turned into outlines on Linux (text/text_outline.hh): Fontconfig finds the fonts, HarfBuzz shapes
 * the letters and gives their outlines, FriBidi orders right-to-left scripts. Lines, wrapping, alignment and carets are
 * worked out here, as DirectWrite does on Windows. */

#include "text/text_outline.hh"

#include <fontconfig/fontconfig.h>
#include <fribidi.h>
#include <hb-ot.h>
#include <hb.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <tuple>
#include <unordered_map>

namespace oanim {

/* Layout units to a document unit, as on Windows. */
static constexpr float SCALE = 1000.0f;
/* HarfBuzz's units to a font's em: whole numbers, so fine ones. */
static constexpr int EM = 1 << 16;

/* --- Fonts ------------------------------------------------------------------------------------- */

namespace {

struct FontFace {
  hb_font_t *font = nullptr;
  /* Above and below the baseline, and the space between lines, in ems. */
  float ascent = 1.0f, descent = 0.25f, gap = 0.0f;
};

/* A family in a weight, and what fills in for letters it lacks: the fonts Fontconfig puts after it, opened as they are
 * needed. */
struct FontStack {
  FcPattern *wanted = nullptr;
  FcFontSet *sorted = nullptr;
  std::vector<std::unique_ptr<FontFace>> faces;

  const FontFace *face(int index);
  /* The face for these characters: the family's own when it has them, or when nothing does. */
  const FontFace *face_for(const std::vector<uint32_t> &chars);
};

const FontFace *FontStack::face(int index)
{
  if (!sorted || index >= sorted->nfont) {
    return nullptr;
  }
  faces.resize(std::max(faces.size(), size_t(sorted->nfont)));
  std::unique_ptr<FontFace> &out = faces[size_t(index)];
  if (out) {
    return out->font ? out.get() : nullptr;
  }
  out = std::make_unique<FontFace>();
  FcPattern *pattern = FcFontRenderPrepare(nullptr, wanted, sorted->fonts[index]);
  FcChar8 *file = nullptr;
  int place = 0;
  if (!pattern || FcPatternGetString(pattern, FC_FILE, 0, &file) != FcResultMatch) {
    if (pattern) {
      FcPatternDestroy(pattern);
    }
    return nullptr;
  }
  FcPatternGetInteger(pattern, FC_INDEX, 0, &place);
  hb_blob_t *blob = hb_blob_create_from_file_or_fail(reinterpret_cast<const char *>(file));
  hb_face_t *face = blob ? hb_face_create(blob, unsigned(place & 0xffff)) : nullptr;
  if (face && hb_face_get_glyph_count(face) > 0) {
    out->font = hb_font_create(face);
    hb_font_set_scale(out->font, EM, EM);
    /* One font of a variable file: one it names (counted from 1 in the index's upper half), or its axes given. */
    if (const int named = (place >> 16) & 0x7fff; named > 0) {
      hb_font_set_var_named_instance(out->font, unsigned(named - 1));
    }
    FcChar8 *axes = nullptr;
    if (FcPatternGetString(pattern, FC_FONT_VARIATIONS, 0, &axes) == FcResultMatch) {
      std::vector<hb_variation_t> set;
      const std::string all = reinterpret_cast<const char *>(axes);
      for (size_t at = 0; at < all.size();) {
        const size_t end = std::min(all.find(',', at), all.size());
        hb_variation_t one;
        if (hb_variation_from_string(all.data() + at, int(end - at), &one)) {
          set.push_back(one);
        }
        at = end + 1;
      }
      hb_font_set_variations(out->font, set.data(), unsigned(set.size()));
    }
    /* A family without a bold or an italic of its own has it made from its regular letters. */
    FcBool embolden = FcFalse;
    if (FcPatternGetBool(pattern, FC_EMBOLDEN, 0, &embolden) == FcResultMatch && embolden) {
      hb_font_set_synthetic_bold(out->font, 0.03f, 0.03f, false);
    }
    FcMatrix *matrix = nullptr;
    if (FcPatternGetMatrix(pattern, FC_MATRIX, 0, &matrix) == FcResultMatch && matrix->yy != 0.0) {
      hb_font_set_synthetic_slant(out->font, float(matrix->xy / matrix->yy));
    }
    hb_font_extents_t extents{};
    if (hb_font_get_h_extents(out->font, &extents) && extents.ascender > extents.descender) {
      out->ascent = float(extents.ascender) / EM;
      out->descent = -float(extents.descender) / EM;
      out->gap = std::max(float(extents.line_gap), 0.0f) / EM;
    }
  }
  hb_face_destroy(face);
  hb_blob_destroy(blob);
  FcPatternDestroy(pattern);
  return out->font ? out.get() : nullptr;
}

const FontFace *FontStack::face_for(const std::vector<uint32_t> &chars)
{
  const FontFace *own = nullptr;
  for (int i = 0; sorted && i < sorted->nfont; i++) {
    FcCharSet *has = nullptr;
    FcBool color = FcFalse;
    FcPatternGetBool(sorted->fonts[i], FC_COLOR, 0, &color);
    const bool all = FcPatternGetCharSet(sorted->fonts[i], FC_CHARSET, 0, &has) == FcResultMatch &&
                     std::all_of(chars.begin(), chars.end(), [&](uint32_t c) { return FcCharSetHasChar(has, c); });
    if (own && (!all || color)) {
      /* (A colour font's letters are pictures, with no outlines to take.) */
      continue;
    }
    const FontFace *f = face(i);
    if (f && all) {
      return f;
    }
    own = own ? own : f;
  }
  return own;
}

}  // namespace

static FontStack &font_stack(const std::string &family, int weight, bool italic)
{
  static std::map<std::tuple<std::string, int, bool>, FontStack> stacks;
  const auto key = std::make_tuple(family, weight, italic);
  if (auto found = stacks.find(key); found != stacks.end()) {
    return found->second;
  }
  FontStack &out = stacks[key];
  out.wanted = FcPatternCreate();
  FcPatternAddString(out.wanted, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family.c_str()));
  FcPatternAddDouble(out.wanted, FC_WEIGHT, FcWeightFromOpenTypeDouble(std::clamp(weight, 1, 999)));
  FcPatternAddInteger(out.wanted, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
  FcPatternAddBool(out.wanted, FC_OUTLINE, FcTrue);
  FcConfigSubstitute(nullptr, out.wanted, FcMatchPattern);
  FcDefaultSubstitute(out.wanted);
  FcResult result = FcResultMatch;
  out.sorted = FcFontSort(nullptr, out.wanted, FcFalse, nullptr, &result);
  return out;
}

/* --- Layout ------------------------------------------------------------------------------------ */

namespace {

struct Glyph {
  hb_codepoint_t id = 0;
  float advance = 0.0f, dx = 0.0f, dy = 0.0f;
};

/* Letters that are shaped together (most often one): what a line breaks between. */
struct Cluster {
  /* Where it is in the text, and where each letter it shows as one begins (a ligature's). */
  int start = 0, length = 0;
  std::vector<int> stops;
  const FontFace *face = nullptr;
  float size = 0.0f;
  std::vector<Glyph> glyphs;
  float width = 0.0f;
  int level = 0;
  bool space = false;
  /* A line may end after it. */
  bool breaks = false;
  /* Its left end, from the layout's. */
  float x = 0.0f;
};

struct Line {
  int start = 0, length = 0, newline = 0;
  size_t first = 0, last = 0;
  /* Its clusters from left to right. */
  std::vector<size_t> order;
  float top = 0.0f, height = 0.0f, baseline = 0.0f, left = 0.0f, width = 0.0f;
};

struct Layout {
  std::u16string text;
  std::vector<int> run_start;
  std::vector<Cluster> clusters;
  std::vector<Line> lines;
  float shift_x = 0.0f, width = 0.0f, height = 0.0f;
};

}  // namespace

static std::string layout_key(const TextSettings &text)
{
  std::string key;
  const auto put = [&](const void *data, size_t size) { key.append(static_cast<const char *>(data), size); };
  for (const TextRun &run : text.runs) {
    const size_t n = run.text.size(), f = run.font.size();
    put(&n, sizeof(n));
    key += run.text;
    put(&f, sizeof(f));
    key += run.font;
    put(&run.weight, sizeof(run.weight));
    put(&run.italic, sizeof(run.italic));
    put(&run.size, sizeof(run.size));
  }
  put(&text.align, sizeof(text.align));
  put(&text.line_spacing, sizeof(text.line_spacing));
  put(&text.letter_spacing, sizeof(text.letter_spacing));
  put(&text.word_spacing, sizeof(text.word_spacing));
  put(&text.box_width, sizeof(text.box_width));
  return key;
}

static bool is_newline(char16_t c)
{
  return c == u'\n' || c == u'\r' || c == u'\v' || c == u'\f' || c == 0x85 || c == 0x2028 || c == 0x2029;
}

static bool is_space(uint32_t c)
{
  return c == ' ' || c == '\t' || c == 0x1680 || (c >= 0x2000 && c <= 0x200a && c != 0x2007) || c == 0x205f || c == 0x3000;
}

/* Scripts written without spaces between words: a line may end after any letter. */
static bool breaks_anywhere(uint32_t c)
{
  return (c >= 0x2e80 && c <= 0xa4cf && c != 0x3000) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff66 && c <= 0xff9d) ||
         (c >= 0x20000 && c <= 0x3ffff);
}

/* Closing marks and small letters, which never begin a line there. */
static bool never_first(uint32_t c)
{
  static const std::u32string marks =
      U"\u3001\u3002\uff0c\uff0e\u30fb\uff1a\uff1b\uff1f\uff01\uff09\uff3d\uff5d\u300d\u300f\u3011\u3009\u300b\u3015"
      U"\u2026\u2025\u30fc\u3005\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u30a1\u30a3\u30a5\u30a7\u30a9"
      U"\u30c3\u30e3\u30e5\u30e7)]},.!?:;%";
  return marks.find(char32_t(c)) != std::u32string::npos;
}

/* Opening marks, which never end one. */
static bool never_last(uint32_t c)
{
  static const std::u32string marks = U"\uff08\uff3b\uff5b\u300c\u300e\u3010\u3008\u300a\u3014([{";
  return marks.find(char32_t(c)) != std::u32string::npos;
}

namespace {

/* A character as the layout takes it. */
struct Char {
  uint32_t code = 0;
  int at = 0, length = 1;
  int run = 0;
  hb_script_t script = HB_SCRIPT_COMMON;
  int level = 0;
  /* Goes with the one before it: an accent, a joined emoji's next part. */
  bool joined = false;
  const FontFace *face = nullptr;
};

}  // namespace

/* A paragraph's characters, up to its new line. */
static std::vector<Char> paragraph_chars(const Layout &l, int from, int to)
{
  hb_unicode_funcs_t *unicode = hb_unicode_funcs_get_default();
  std::vector<Char> out;
  for (int i = from; i < to;) {
    Char c;
    c.at = i;
    c.code = l.text[size_t(i)];
    if (c.code >= 0xd800 && c.code <= 0xdbff && i + 1 < to && l.text[size_t(i + 1)] >= 0xdc00 &&
        l.text[size_t(i + 1)] <= 0xdfff)
    {
      c.code = 0x10000 + ((c.code - 0xd800) << 10) + (l.text[size_t(i + 1)] - 0xdc00);
      c.length = 2;
    }
    for (size_t r = 0; r < l.run_start.size(); r++) {
      if (l.run_start[r] <= i) {
        c.run = int(r);
      }
    }
    const hb_unicode_general_category_t category = hb_unicode_general_category(unicode, c.code);
    c.joined = !out.empty() && (category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
                                category == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK ||
                                category == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK || c.code == 0x200d ||
                                out.back().code == 0x200d || (c.code >= 0x1f3fb && c.code <= 0x1f3ff));
    c.script = hb_unicode_script(unicode, c.code);
    i += c.length;
    out.push_back(c);
  }
  /* A space or a mark goes with the script it is among. */
  const auto shared = [](hb_script_t s) {
    return s == HB_SCRIPT_COMMON || s == HB_SCRIPT_INHERITED || s == HB_SCRIPT_UNKNOWN;
  };
  hb_script_t script = HB_SCRIPT_LATIN;
  for (const Char &c : out) {
    if (!shared(c.script)) {
      script = c.script;
      break;
    }
  }
  for (Char &c : out) {
    script = shared(c.script) ? script : c.script;
    c.script = script;
  }
  if (!out.empty()) {
    const FriBidiStrIndex count = FriBidiStrIndex(out.size());
    std::vector<FriBidiChar> codes(out.size());
    for (size_t i = 0; i < out.size(); i++) {
      codes[i] = out[i].code;
    }
    std::vector<FriBidiCharType> types(out.size());
    std::vector<FriBidiBracketType> brackets(out.size());
    std::vector<FriBidiLevel> levels(out.size());
    fribidi_get_bidi_types(codes.data(), count, types.data());
    fribidi_get_bracket_types(codes.data(), count, types.data(), brackets.data());
    /* Lines run from the left, whatever they begin with, as on Windows. */
    FriBidiParType direction = FRIBIDI_PAR_LTR;
    if (fribidi_get_par_embedding_levels_ex(types.data(), brackets.data(), count, &direction, levels.data()) > 0) {
      for (size_t i = 0; i < out.size(); i++) {
        out[i].level = levels[i];
      }
    }
  }
  return out;
}

static FontStack &run_fonts(const TextRun &run)
{
  return font_stack(run.font, run.weight, run.italic);
}

static float run_em(const TextRun &run)
{
  return std::max(run.size, 1e-4f) * SCALE;
}

/* A paragraph's letters shaped, onto the end of the layout's clusters. */
static void shape_paragraph(Layout &l, const TextSettings &text, std::vector<Char> &chars)
{
  /* Each letter with its marks takes one font that has them all. */
  for (size_t i = 0; i < chars.size();) {
    std::vector<uint32_t> codes;
    size_t end = i;
    while (end < chars.size() && (end == i || (chars[end].joined && chars[end].run == chars[i].run))) {
      /* (A joiner and a variation's mark show nothing themselves.) */
      if (chars[end].code != 0x200d && (chars[end].code & ~0xfu) != 0xfe00 && chars[end].code >= 0x20) {
        codes.push_back(chars[end].code);
      }
      end++;
    }
    const FontFace *face = run_fonts(text.runs[size_t(chars[i].run)]).face_for(codes);
    for (; i < end; i++) {
      chars[i].face = face;
    }
  }
  const auto alike = [&](const Char &a, const Char &b) {
    const TextRun &ra = text.runs[size_t(a.run)], &rb = text.runs[size_t(b.run)];
    return a.face == b.face && a.level == b.level && a.script == b.script && ra.size == rb.size;
  };
  hb_buffer_t *buffer = hb_buffer_create();
  for (size_t i = 0; i < chars.size();) {
    size_t end = i + 1;
    while (end < chars.size() && alike(chars[i], chars[end])) {
      end++;
    }
    const Char &first = chars[i];
    const int from = first.at, to = chars[end - 1].at + chars[end - 1].length;
    const float em = run_em(text.runs[size_t(first.run)]);
    std::vector<Cluster> made;
    const auto cluster_at = [&](int start) {
      Cluster c;
      c.start = start;
      c.face = first.face;
      c.size = em;
      c.level = first.level;
      return c;
    };
    if (first.face) {
      hb_buffer_clear_contents(buffer);
      hb_buffer_add_utf16(buffer, reinterpret_cast<const uint16_t *>(l.text.data()), int(l.text.size()), unsigned(from),
                          to - from);
      hb_buffer_set_direction(buffer, (first.level & 1) ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
      hb_buffer_set_script(buffer, first.script);
      hb_buffer_set_language(buffer, hb_language_from_string("en-us", -1));
      hb_shape(first.face->font, buffer, nullptr, 0);
      unsigned count = 0;
      const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);
      const hb_glyph_position_t *at = hb_buffer_get_glyph_positions(buffer, &count);
      const float unit = em / float(EM);
      for (unsigned g = 0; g < count; g++) {
        if (made.empty() || made.back().start != int(info[g].cluster)) {
          made.push_back(cluster_at(int(info[g].cluster)));
        }
        made.back().glyphs.push_back({info[g].codepoint, float(at[g].x_advance) * unit, float(at[g].x_offset) * unit,
                                      float(at[g].y_offset) * unit});
      }
    }
    /* In the text's order (right-to-left glyphs come from left to right). */
    std::stable_sort(made.begin(), made.end(), [](const Cluster &a, const Cluster &b) { return a.start < b.start; });
    if (made.empty()) {
      made.push_back(cluster_at(from));
    }
    made.front().start = from;
    size_t k = i;
    for (size_t c = 0; c < made.size(); c++) {
      Cluster &one = made[c];
      one.length = (c + 1 < made.size() ? made[c + 1].start : to) - one.start;
      size_t last = k;
      for (; k < end && chars[k].at < one.start + one.length; k++) {
        if (one.stops.empty() || !chars[k].joined) {
          one.stops.push_back(chars[k].at);
        }
        last = k;
      }
      if (one.stops.empty()) {
        one.stops.push_back(one.start);
      }
      const uint32_t code = chars[last].code;
      one.space = is_space(code);
      const uint32_t next = last + 1 < chars.size() ? chars[last + 1].code : 0;
      const bool letter_next = next && !is_space(next);
      const bool hyphen = (code == '-' || code == 0x2010) && last > 0 && !is_space(chars[last - 1].code) &&
                          !(next >= '0' && next <= '9');
      const bool dash = code == 0x200b || code == 0xad || code == 0x2013 || code == 0x2014;
      const bool anywhere = (breaks_anywhere(code) || breaks_anywhere(next)) && !never_first(next) && !never_last(code);
      one.breaks = one.space || (letter_next && (dash || hyphen || anywhere));
      /* Spacing goes after every letter, and more after each space. */
      const float extra = (text.letter_spacing * float(one.stops.size()) + (code == ' ' ? text.word_spacing : 0.0f)) * em;
      if (!one.glyphs.empty() && extra != 0.0f) {
        one.glyphs.back().advance += extra;
      }
      for (const Glyph &g : one.glyphs) {
        one.width += g.advance;
      }
      l.clusters.push_back(std::move(one));
    }
    i = end;
  }
  hb_buffer_destroy(buffer);
}

/* The clusters of a line from left to right: each run of a higher level turned round, from the highest (rule L2 of the
 * Unicode Bidirectional Algorithm), spaces at its end at the line's own. */
static void line_order(const Layout &l, Line &line)
{
  std::vector<int> levels;
  for (size_t c = line.first; c < line.last; c++) {
    line.order.push_back(c);
    levels.push_back(l.clusters[c].level);
  }
  for (size_t k = levels.size(); k > 0 && l.clusters[line.first + k - 1].space; k--) {
    levels[k - 1] = 0;
  }
  const int highest = levels.empty() ? 0 : *std::max_element(levels.begin(), levels.end());
  for (int level = highest; level > 0; level--) {
    for (size_t k = 0; k < levels.size();) {
      size_t end = k;
      while (end < levels.size() && levels[end] >= level) {
        end++;
      }
      std::reverse(line.order.begin() + ptrdiff_t(k), line.order.begin() + ptrdiff_t(end));
      std::reverse(levels.begin() + ptrdiff_t(k), levels.begin() + ptrdiff_t(end));
      k = end + 1;
    }
  }
}

/* Broken into lines: where a line may end, or, a word wider than the box, between two of its letters. */
static void break_lines(Layout &l, const TextSettings &text, float room, std::vector<bool> &r_ends_paragraph)
{
  const int size = int(l.text.size());
  for (int from = 0; from <= size;) {
    int to = from;
    while (to < size && !is_newline(l.text[size_t(to)])) {
      to++;
    }
    const bool pair = to + 1 < size && l.text[size_t(to)] == u'\r' && l.text[size_t(to + 1)] == u'\n';
    const int newline = to >= size ? 0 : pair ? 2 : 1;
    std::vector<Char> chars = paragraph_chars(l, from, to);
    size_t at = l.clusters.size();
    shape_paragraph(l, text, chars);
    const size_t end = l.clusters.size();
    do {
      size_t stop = at, allowed = at;
      float width = 0.0f;
      while (stop < end) {
        const Cluster &c = l.clusters[stop];
        /* A line's last spaces may hang past the edge. */
        if (!c.space && width + c.width > room && stop > at) {
          break;
        }
        width += c.width;
        stop++;
        if (c.breaks) {
          allowed = stop;
        }
      }
      if (stop < end && allowed > at) {
        stop = allowed;
      }
      Line line;
      line.first = at;
      line.last = stop;
      line.start = at < end ? l.clusters[at].start : to;
      line.length = (stop < end ? l.clusters[stop].start : to + newline) - line.start;
      line.newline = stop < end ? 0 : newline;
      l.lines.push_back(line);
      r_ends_paragraph.push_back(stop >= end);
      at = stop;
    } while (at < end);
    from = to + newline;
    if (newline == 0) {
      break;
    }
  }
}

static std::shared_ptr<Layout> make_layout(const TextSettings &settings)
{
  auto out = std::make_shared<Layout>();
  Layout &l = *out;
  TextSettings text = settings;
  if (text.runs.empty()) {
    text.runs.emplace_back();
  }
  for (const TextRun &run : text.runs) {
    l.run_start.push_back(int(l.text.size()));
    l.text += utf8_to_utf16(run.text);
  }
  const bool boxed = text.box_width > 0.0f;
  const float room = boxed ? text.box_width * SCALE : std::numeric_limits<float>::max();
  std::vector<bool> ends_paragraph;
  break_lines(l, text, room, ends_paragraph);

  float top = 0.0f;
  for (Line &line : l.lines) {
    /* As tall as its tallest font; an empty one, as the style it would be typed in. */
    float ascent = 0.0f, below = 0.0f;
    const auto take = [&](const FontFace *face, float em) {
      ascent = std::max(ascent, (face ? face->ascent : 1.0f) * em);
      below = std::max(below, (face ? face->descent + face->gap : 0.25f) * em);
    };
    for (size_t c = line.first; c < line.last; c++) {
      take(l.clusters[c].face, l.clusters[c].size);
    }
    if (line.first == line.last) {
      size_t run = 0;
      for (size_t r = 0; r < text.runs.size(); r++) {
        if (l.run_start[r] <= std::max(line.start - (line.newline ? 0 : 1), 0)) {
          run = r;
        }
      }
      take(run_fonts(text.runs[run]).face(0), run_em(text.runs[run]));
    }
    line.top = top;
    line.baseline = top + ascent;
    line.height = (ascent + below) * std::max(text.line_spacing, 0.01f);
    top += line.height;
    line_order(l, line);
    for (size_t c = line.first; c < line.last; c++) {
      line.width += l.clusters[c].width;
    }
    l.width = std::max(l.width, line.width);
  }
  l.height = top;
  l.width = std::max(l.width, 1e-3f);

  for (size_t i = 0; i < l.lines.size(); i++) {
    Line &line = l.lines[i];
    float shown = line.width;
    size_t last = line.last;
    for (; last > line.first && l.clusters[last - 1].space; last--) {
      shown -= l.clusters[last - 1].width;
    }
    const float space = std::max((boxed ? room : l.width) - shown, 0.0f);
    if (text.align == TextAlign::Center) {
      line.left = space * 0.5f;
    }
    else if (text.align == TextAlign::Right) {
      line.left = space;
    }
    else if (text.align == TextAlign::Justify && boxed && !ends_paragraph[i]) {
      const auto gaps = std::count_if(l.clusters.begin() + ptrdiff_t(line.first), l.clusters.begin() + ptrdiff_t(last),
                                      [](const Cluster &c) { return c.space; });
      for (size_t c = line.first; gaps > 0 && c < last; c++) {
        if (l.clusters[c].space) {
          l.clusters[c].width += space / float(gaps);
        }
      }
    }
    float x = line.left;
    for (const size_t c : line.order) {
      l.clusters[c].x = x;
      x += l.clusters[c].width;
    }
  }
  if (!boxed) {
    l.shift_x = text.align == TextAlign::Center ? -l.width * 0.5f : text.align == TextAlign::Right ? -l.width : 0.0f;
  }
  return out;
}

static std::shared_ptr<Layout> layout_of(const TextSettings &text)
{
  static std::unordered_map<std::string, std::shared_ptr<Layout>> cache;
  const std::string key = layout_key(text);
  if (auto found = cache.find(key); found != cache.end()) {
    return found->second;
  }
  if (cache.size() > 64) {
    cache.clear();
  }
  return cache.emplace(key, make_layout(text)).first->second;
}

static float2 to_layer(const Layout &l, float x, float y)
{
  return {(x + l.shift_x) / SCALE, -y / SCALE};
}

/* --- Outlines ---------------------------------------------------------------------------------- */

namespace {

struct Segment {
  float2 a, c1, c2, b;
};
using Figure = std::vector<Segment>;

/* A glyph's figures, in the font's units (y up). */
struct OutlineSink {
  std::vector<Figure> figures;
  float2 at, start;

  void line_to(float2 b)
  {
    if (distance(at, b) < 1e-2f) {
      return;
    }
    figures.back().push_back({at, at + (b - at) / 3.0f, at + (b - at) * (2.0f / 3.0f), b});
    at = b;
  }
};

void draw_move(hb_draw_funcs_t *, void *data, hb_draw_state_t *, float x, float y, void *)
{
  auto &sink = *static_cast<OutlineSink *>(data);
  sink.figures.emplace_back();
  sink.at = sink.start = {x, y};
}

void draw_line(hb_draw_funcs_t *, void *data, hb_draw_state_t *, float x, float y, void *)
{
  static_cast<OutlineSink *>(data)->line_to({x, y});
}

void draw_quadratic(hb_draw_funcs_t *, void *data, hb_draw_state_t *, float cx, float cy, float x, float y, void *)
{
  auto &sink = *static_cast<OutlineSink *>(data);
  const float2 c(cx, cy), b(x, y);
  sink.figures.back().push_back({sink.at, sink.at + (c - sink.at) * (2.0f / 3.0f), b + (c - b) * (2.0f / 3.0f), b});
  sink.at = b;
}

void draw_cubic(hb_draw_funcs_t *, void *data, hb_draw_state_t *, float ax, float ay, float bx, float by, float x, float y,
                void *)
{
  auto &sink = *static_cast<OutlineSink *>(data);
  sink.figures.back().push_back({sink.at, {ax, ay}, {bx, by}, {x, y}});
  sink.at = {x, y};
}

void draw_close(hb_draw_funcs_t *, void *data, hb_draw_state_t *, void *)
{
  auto &sink = *static_cast<OutlineSink *>(data);
  sink.line_to(sink.start);
  if (sink.figures.back().size() < 2) {
    sink.figures.pop_back();
  }
}

}  // namespace

static hb_draw_funcs_t *outline_funcs()
{
  static hb_draw_funcs_t *funcs = [] {
    hb_draw_funcs_t *f = hb_draw_funcs_create();
    hb_draw_funcs_set_move_to_func(f, draw_move, nullptr, nullptr);
    hb_draw_funcs_set_line_to_func(f, draw_line, nullptr, nullptr);
    hb_draw_funcs_set_quadratic_to_func(f, draw_quadratic, nullptr, nullptr);
    hb_draw_funcs_set_cubic_to_func(f, draw_cubic, nullptr, nullptr);
    hb_draw_funcs_set_close_path_func(f, draw_close, nullptr, nullptr);
    return f;
  }();
  return funcs;
}

/* A shape of one glyph, its origin at `x` on `baseline`. */
static void add_glyph(VectorDrawing &drawing, const TextSettings &text, const Layout &l, const std::vector<Figure> &figures,
                      float unit, float x, float baseline, int char_pos)
{
  size_t run_index = 0;
  for (size_t r = 0; r < l.run_start.size(); r++) {
    if (l.run_start[r] <= char_pos) {
      run_index = r;
    }
  }
  const TextRun &run = text.runs[run_index];
  const auto place = [&](float2 p) {
    const float above = p.y * unit;
    /* The slant: across by its height above the baseline. */
    return to_layer(l, x + p.x * unit + text.shear * above, baseline - above);
  };
  Shape shape;
  shape.id = drawing.next_id++;
  shape.fill_rule = FillRule::NonZero;
  shape.has_fill = run.has_fill;
  shape.has_outline = run.has_outline;
  shape.style = run.style;
  shape.material = run.material;
  shape.material_last = run.material_last;
  /* Named after its letter (a surrogate pair whole). */
  const char16_t letter = l.text[size_t(char_pos)];
  const bool pair = char_pos + 1 < int(l.text.size()) && letter >= 0xd800 && letter <= 0xdbff;
  shape.name = utf16_to_utf8(l.text.substr(size_t(char_pos), pair ? 2 : 1));
  for (const Figure &figure : figures) {
    Curve curve;
    curve.closed = true;
    const int count = int(figure.size());
    for (int k = 0; k < count; k++) {
      const Segment &seg = figure[size_t(k)];
      const Segment &prev = figure[size_t((k + count - 1) % count)];
      const float2 p = place(seg.a);
      MeshPoint point;
      point.pos = p;
      point.setup_pos = p;
      point.id = drawing.next_id++;
      drawing.points.push_back(point);
      CurvePoint cp;
      cp.point = int(drawing.points.size()) - 1;
      cp.handles_set = true;
      cp.handle_out = place(seg.c1) - p;
      cp.handle_in = place(prev.c2) - p;
      cp.setup_in = cp.handle_in;
      cp.setup_out = cp.handle_out;
      /* Smooth where the curve runs through in a line, sharp at corners (for how a line turns there). */
      const float li = length(cp.handle_in), lo = length(cp.handle_out);
      const bool smooth = li > 1e-7f && lo > 1e-7f && dot(cp.handle_in / li, cp.handle_out / lo) < -0.995f;
      cp.curvature = smooth ? CURVATURE_SMOOTH : CURVATURE_PEAKED;
      curve.points.push_back(cp);
    }
    drawing.curves.push_back(std::move(curve));
    const int c = int(drawing.curves.size()) - 1;
    for (int s = 0; s < count; s++) {
      shape.edges.push_back({c, s});
    }
  }
  drawing.shapes.push_back(std::move(shape));
}

VectorDrawing text_outline_drawing(const TextSettings &text, std::vector<int> *r_chars)
{
  VectorDrawing drawing;
  const std::shared_ptr<Layout> l = layout_of(text);
  for (const Line &line : l->lines) {
    for (const size_t c : line.order) {
      const Cluster &cluster = l->clusters[c];
      const float unit = cluster.size / float(EM);
      float pen = cluster.x;
      for (const Glyph &g : cluster.glyphs) {
        OutlineSink sink;
        hb_font_draw_glyph(cluster.face->font, g.id, outline_funcs(), &sink);
        if (!sink.figures.empty()) {
          add_glyph(drawing, text, *l, sink.figures, unit, pen + g.dx, line.baseline - g.dy, cluster.start);
          if (r_chars) {
            r_chars->push_back(cluster.start);
          }
        }
        pen += g.advance;
      }
    }
  }
  return drawing;
}

/* --- Carets and hits ------------------------------------------------------------------------- */

/* The line `pos` is on: one holds its positions up to its end (after a new line, the next begins). */
static size_t line_of(const Layout &l, int pos)
{
  size_t i = 0;
  while (i + 1 < l.lines.size() && pos >= l.lines[i].start + l.lines[i].length) {
    i++;
  }
  return i;
}

/* Where a letter of a cluster begins, across: letters shown as one share its width. */
static float stop_x(const Cluster &c, size_t stop)
{
  const float along = c.width * float(stop) / float(c.stops.size());
  return (c.level & 1) ? c.x + c.width - along : c.x + along;
}

static float caret_x(const Layout &l, const Line &line, int pos)
{
  for (size_t k = line.first; k < line.last; k++) {
    const Cluster &c = l.clusters[k];
    if (pos < c.start + c.length) {
      size_t stop = 0;
      while (stop + 1 < c.stops.size() && c.stops[stop + 1] <= pos) {
        stop++;
      }
      return stop_x(c, stop);
    }
  }
  if (line.first == line.last) {
    return line.left;
  }
  const Cluster &end = l.clusters[line.last - 1];
  return stop_x(end, end.stops.size());
}

TextCaret text_caret(const TextSettings &text, int pos)
{
  const std::shared_ptr<Layout> l = layout_of(text);
  pos = std::clamp(pos, 0, int(l->text.size()));
  const Line &line = l->lines[line_of(*l, pos)];
  const float x = caret_x(*l, line, pos);
  return {to_layer(*l, x, line.top), to_layer(*l, x, line.top + line.height)};
}

/* The position on a line nearest `x`. */
static int line_hit(const Layout &l, const Line &line, float x)
{
  int best = line.start;
  float nearest = std::numeric_limits<float>::max();
  for (const size_t k : line.order) {
    const Cluster &c = l.clusters[k];
    for (size_t stop = 0; stop <= c.stops.size(); stop++) {
      const float away = std::abs(stop_x(c, stop) - x);
      if (away < nearest) {
        nearest = away;
        best = stop < c.stops.size() ? c.stops[stop] : c.start + c.length;
      }
    }
  }
  return best;
}

int text_hit(const TextSettings &text, float2 p)
{
  const std::shared_ptr<Layout> l = layout_of(text);
  const float x = p.x * SCALE - l->shift_x, y = -p.y * SCALE;
  size_t i = 0;
  while (i + 1 < l->lines.size() && y >= l->lines[i].top + l->lines[i].height) {
    i++;
  }
  return line_hit(*l, l->lines[i], x);
}

std::vector<TextBox> text_selection(const TextSettings &text, int from, int to)
{
  std::vector<TextBox> out;
  const std::shared_ptr<Layout> l = layout_of(text);
  if (from > to) {
    std::swap(from, to);
  }
  from = std::max(from, 0);
  for (const Line &line : l->lines) {
    if (to <= from || to <= line.start || from >= line.start + line.length) {
      continue;
    }
    /* Letters side by side make one box; a stretch written the other way can split it. */
    std::vector<std::pair<float, float>> spans;
    for (const size_t k : line.order) {
      const Cluster &c = l->clusters[k];
      for (size_t i = 0; i < c.stops.size(); i++) {
        const size_t stop = (c.level & 1) ? c.stops.size() - 1 - i : i;
        if (c.stops[stop] < from || c.stops[stop] >= to) {
          continue;
        }
        const float p = stop_x(c, stop), q = stop_x(c, stop + 1);
        const float a = std::min(p, q), b = std::max(p, q);
        if (!spans.empty() && std::abs(spans.back().second - a) < 1e-2f) {
          spans.back().second = b;
        }
        else {
          spans.push_back({a, b});
        }
      }
    }
    if (spans.empty()) {
      const float x = caret_x(*l, line, from);
      spans.push_back({x, x});
    }
    for (const auto &[a, b] : spans) {
      out.push_back({to_layer(*l, a, line.top + line.height), to_layer(*l, b, line.top)});
    }
  }
  return out;
}

int text_line_start(const TextSettings &text, int pos)
{
  const std::shared_ptr<Layout> l = layout_of(text);
  return l->lines[line_of(*l, pos)].start;
}

int text_line_end(const TextSettings &text, int pos)
{
  const std::shared_ptr<Layout> l = layout_of(text);
  const size_t i = line_of(*l, pos);
  const Line &line = l->lines[i];
  int end = line.start + line.length - line.newline;
  /* A wrapped line ends before its trailing space, so the caret stays on it. */
  if (line.newline == 0 && i + 1 < l->lines.size() && end > line.start && l->text[size_t(end - 1)] == u' ') {
    end--;
  }
  return end;
}

int text_line_step(const TextSettings &text, int pos, int lines_by)
{
  const std::shared_ptr<Layout> l = layout_of(text);
  const size_t line = line_of(*l, pos);
  const int target = int(line) + lines_by;
  if (target < 0) {
    return 0;
  }
  if (target >= int(l->lines.size())) {
    return int(l->text.size());
  }
  return line_hit(*l, l->lines[size_t(target)], caret_x(*l, l->lines[line], pos));
}

TextBox text_bounds(const TextSettings &text)
{
  const std::shared_ptr<Layout> l = layout_of(text);
  const float right = text.box_width > 0.0f ? text.box_width * SCALE : l->width;
  const float2 a = to_layer(*l, 0.0f, 0.0f), b = to_layer(*l, right, l->height);
  return {{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
}

/* --- Installed fonts --------------------------------------------------------------------------- */

/* `take(pattern)` for every font with outlines. */
template<typename Take> static void each_font(Take &&take)
{
  FcPattern *any = FcPatternCreate();
  FcPatternAddBool(any, FC_OUTLINE, FcTrue);
  FcObjectSet *what = FcObjectSetCreate();
  for (const char *object : {FC_FAMILY, FC_FAMILYLANG, FC_POSTSCRIPT_NAME, FC_WEIGHT, FC_SLANT}) {
    FcObjectSetAdd(what, object);
  }
  if (FcFontSet *fonts = FcFontList(nullptr, any, what)) {
    for (int i = 0; i < fonts->nfont; i++) {
      take(fonts->fonts[i]);
    }
    FcFontSetDestroy(fonts);
  }
  FcObjectSetDestroy(what);
  FcPatternDestroy(any);
}

static std::string pattern_text(const FcPattern *pattern, const char *object, int index)
{
  FcChar8 *text = nullptr;
  return FcPatternGetString(pattern, object, index, &text) == FcResultMatch ? reinterpret_cast<const char *>(text) : "";
}

/* A font's family, in English where it says it so. */
static std::string family_name(const FcPattern *pattern)
{
  for (int i = 0;; i++) {
    const std::string language = pattern_text(pattern, FC_FAMILYLANG, i);
    if (language.empty()) {
      return pattern_text(pattern, FC_FAMILY, 0);
    }
    if (language == "en") {
      return pattern_text(pattern, FC_FAMILY, i);
    }
  }
}

static bool name_less(const std::string &a, const std::string &b)
{
  return FcStrCmpIgnoreCase(reinterpret_cast<const FcChar8 *>(a.c_str()), reinterpret_cast<const FcChar8 *>(b.c_str())) < 0;
}

const std::vector<std::string> &text_font_families()
{
  static const std::vector<std::string> families = [] {
    std::vector<std::string> out;
    each_font([&](const FcPattern *p) {
      if (std::string name = family_name(p); !name.empty()) {
        out.push_back(std::move(name));
      }
    });
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    std::stable_sort(out.begin(), out.end(), name_less);
    return out;
  }();
  return families;
}

const std::string &text_font_default()
{
  static const std::string family = [] {
    FcPattern *wanted = FcNameParse(reinterpret_cast<const FcChar8 *>("sans-serif"));
    FcConfigSubstitute(nullptr, wanted, FcMatchPattern);
    FcDefaultSubstitute(wanted);
    std::string name;
    FcResult result = FcResultMatch;
    if (FcPattern *match = FcFontMatch(nullptr, wanted, &result)) {
      name = pattern_text(match, FC_FAMILY, 0);
      FcPatternDestroy(match);
    }
    FcPatternDestroy(wanted);
    return name.empty() ? std::string("DejaVu Sans") : name;
  }();
  return family;
}

bool text_font_installed(const std::string &family)
{
  /* By any of its names: another language's, or a style's own ("Arial Black"). */
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    each_font([&](const FcPattern *p) {
      for (int i = 0;; i++) {
        std::string name = pattern_text(p, FC_FAMILY, i);
        if (name.empty()) {
          break;
        }
        out.push_back(std::move(name));
      }
    });
    std::sort(out.begin(), out.end(), name_less);
    return out;
  }();
  return std::binary_search(names.begin(), names.end(), family, name_less);
}

std::vector<std::string> text_missing_fonts(const TextSettings &text)
{
  std::vector<std::string> out;
  for (const TextRun &run : text.runs) {
    if (std::find(out.begin(), out.end(), run.font) == out.end() && !text_font_installed(run.font)) {
      out.push_back(run.font);
    }
  }
  return out;
}

bool text_font_from_postscript(const std::string &postscript, std::string *r_family, int *r_weight, bool *r_italic)
{
  bool found = false;
  each_font([&](const FcPattern *p) {
    const std::string name = pattern_text(p, FC_POSTSCRIPT_NAME, 0);
    double weight = FC_WEIGHT_REGULAR;
    /* (A variable file gives a range of weights: the fonts in it that have names are listed too.) */
    if (found || name.empty() || name_less(name, postscript) || name_less(postscript, name) ||
        FcPatternGetDouble(p, FC_WEIGHT, 0, &weight) != FcResultMatch)
    {
      return;
    }
    int slant = FC_SLANT_ROMAN;
    FcPatternGetInteger(p, FC_SLANT, 0, &slant);
    *r_family = family_name(p);
    *r_weight = int(std::lround(FcWeightToOpenTypeDouble(weight)));
    *r_italic = slant != FC_SLANT_ROMAN;
    found = true;
  });
  return found;
}

}  // namespace oanim
