#include "data/document.hh"

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "data/camera.hh"
#include "data/media_layer.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace oanim {

/* The output width or height (4 to 16384 pixels); with Linked, setting one sets the other too, at
 * the proportion they were linked at. */
static rna::PropertyRNA resolution_side(const char *id, const char *name, const char *desc, bool is_width)
{
  rna::PropertyRNA prop = rna::def_int<Document>(id, name, desc, is_width ? &Document::width : &Document::height,
                                                 4, 16384);
  prop.set = [is_width](void *data, const rna::Value &v) {
    Document &d = *static_cast<Document *>(data);
    const int value = std::get<int>(v);
    (is_width ? d.width : d.height) = value;
    if (d.resolution_linked && d.resolution_aspect > 0.0f) {
      const float other = is_width ? float(value) / d.resolution_aspect : float(value) * d.resolution_aspect;
      (is_width ? d.height : d.width) = std::clamp(int(std::lround(other)), 4, 16384);
    }
  };
  return prop;
}

const rna::StructRNA &Document::rna()
{
  static const rna::StructRNA srna = [] {
    using namespace rna;
    StructRNA s;
    s.identifier = "Document";
    s.name = "Document";
    s.properties = {
        def_string<Document>("name", "Name", "Name of the document", &Document::name),
        def_int<Document>("frame_start", "Start", "First frame of the animation", &Document::frame_start, 0, 1048574),
        def_int<Document>("frame_end", "End", "Last frame of the animation", &Document::frame_end, 0, 1048574),
        def_bool<Document>("use_preview_range", "Preview Range",
                           "Play, loop and jump within a range of its own, keeping Start and End",
                           &Document::use_preview_range),
        def_int<Document>("frame_preview_start", "Preview Start", "First frame the Preview Range plays",
                          &Document::frame_preview_start, 0, 1048574),
        def_int<Document>("frame_preview_end", "Preview End", "Last frame the Preview Range plays",
                          &Document::frame_preview_end, 0, 1048574),
        [] {
          /* Setting the frame shows its animation at once (for scripts as much as the UI). */
          rna::PropertyRNA prop = def_int<Document>("frame_current", "Current Frame", "Frame shown in the viewport",
                                                    &Document::frame_current, 0, 1048574);
          prop.get = [](const void *data) -> rna::Value {
            return document_frame(*static_cast<const Document *>(data));
          };
          prop.set = [](void *data, const rna::Value &v) {
            Document &doc = *static_cast<Document *>(data);
            document_frame_go(doc, std::get<int>(v));
            document_edit_mode_settle(doc);
            animation_sync(doc);
          };
          return prop;
        }(),
        def_bool<Document>("auto_key", "Auto Keying",
                           "Key changes made on frames other than 0",
                           &Document::auto_key),
        def_enum<Document, AutoKeyMode>(
            "auto_key_mode", "Auto Keying Mode",
            "Add & Replace keys any change; Replace only changes existing keys",
            &Document::auto_key_mode, {{"ADD_REPLACE", "Add & Replace"}, {"REPLACE", "Replace"}}),
        def_bool<Document>("auto_freeze_keys", "Auto-Freeze Keys",
                           "A first key also keys the layer's poses either side, so they hold",
                           &Document::auto_freeze_keys),
        def_bool<Document>("time_together", "Time Together",
                           "Retiming keys retimes the selected channels keyed on the same frames (Alt: just one)",
                           &Document::time_together),
        def_bool<Document>("timeline_only_selected", "Only Selected",
                           "Show only the picked layers and bones; off: every animated layer",
                           &Document::timeline_only_selected),
        def_bool<Document>("timeline_lock", "Lock Timeline",
                           "Keep showing the same layers, whatever is picked",
                           &Document::timeline_lock),
        def_bool<Document>("onion_skin", "Onion Skins",
                           "Show the drawings on nearby frames, faded or as wireframes, in a colour for each side",
                           &Document::onion_skin),
        def_enum<Document, OnionMode>("onion_mode", "Onion Skin Mode",
                                      "Step by the edited layers' keys, or by frames",
                                      &Document::onion_mode, {{"KEYFRAMES", "Keyframes"}, {"FRAMES", "Frames"}}),
        def_enum<Document, OnionStyle>("onion_style", "Onion Skin Style",
                                       "Ghosts as faded pictures behind the drawing, or as wireframes over it "
                                       "(vector layers only)",
                                       &Document::onion_style, {{"FADED", "Faded"}, {"WIREFRAME", "Wireframe"}}),
        def_float<Document>("onion_tint", "Tint",
                            "Faded ghosts: how far their own colours go to the colour of their side (0 to 1)",
                            &Document::onion_tint, 0.0f, 1.0f),
        def_float<Document>("onion_opacity", "Opacity", "Faded ghosts: how strong the nearest ones are (0 to 1)",
                            &Document::onion_opacity, 0.0f, 1.0f),
        def_int<Document>("onion_before", "Before", "How many keys (or frames) back to show", &Document::onion_before,
                          0, 20),
        def_int<Document>("onion_after", "After", "How many keys (or frames) ahead to show", &Document::onion_after,
                          0, 20),
        def_int<Document>("onion_step", "Step", "Frames mode: show every so many frames (2 for animating on twos)",
                          &Document::onion_step, 1, 100),
        def_bool<Document>("onion_fade", "Fade", "Ghosts further from this frame show fainter",
                           &Document::onion_fade),
        def_bool<Document>("onion_all_layers", "All Layers",
                           "Ghost every shown drawing, not just the ones being edited", &Document::onion_all_layers),
        def_bool<Document>("motion_paths", "Motion Paths",
                           "Show a dot per frame where the selected bones, points or layers go",
                           &Document::motion_paths),
        def_int<Document>("path_before", "Keys Before", "How many keys back the paths reach",
                          &Document::path_before, 0, 20),
        def_int<Document>("path_after", "Keys After", "How many keys ahead the paths reach", &Document::path_after,
                          0, 20),
        def_bool<Document>("path_all", "All", "The paths reach over the whole animation", &Document::path_all),
        def_int<Document>("path_step", "Step", "A dot every so many frames (2 for animating on twos)",
                          &Document::path_step, 1, 100),
        def_bool<Document>("path_lines", "Lines", "Join the dots with a line in the path's colour",
                           &Document::path_lines),
        def_bool<Document>("path_show_all", "Show All Paths",
                           "Draw every traced path; off: only the active one ([ and ])",
                           &Document::path_show_all),
        def_bool<Document>("path_own_motion", "Own Motion",
                           "Show only each path's own motion in the Motion Path tool",
                           &Document::path_own_motion),
        def_enum<Document, PathDotColors>(
            "path_dot_colors", "Dot Colour",
            "Colour the dots by time between keys, by speed, or in the path's colour",
            &Document::path_dot_colors,
            {{"TIMING_CURRENT", "Timing (Current Stretch)"},
             {"TIMING_ALL", "Timing (All)"},
             {"SPEED", "Speed"},
             {"PATH", "Path Colour"}}),
        def_enum<Document, PathRelative>(
            "path_relative", "Relative To",
            "Draw paths as they are, as the camera sees them, or relative to a parent",
            &Document::path_relative, {{"WORLD", "World"}, {"CAMERA", "Camera"}, {"PARENT", "Parent"}}),
        def_enum<Document, PlaybackSync>(
            "sync_mode", "Sync",
            "How playback keeps time: every frame, dropping frames, or synced to sound",
            &Document::sync,
            {{"NONE", "Play Every Frame"}, {"FRAME_DROP", "Frame Dropping"}, {"AUDIO_SYNC", "Sync to Audio"}}),
        def_bool<Document>("play_audio", "Play Audio", "Play the document's sound with the animation",
                           &Document::play_audio),
        def_bool<Document>("use_audio_scrub", "Scrubbing", "Play a short bit of the sound at each frame while scrubbing",
                           &Document::audio_scrub),
        def_float_fn<Document>(
            "fps", "Frame Rate", "Frames per second", 1.0f, 240.0f, [](const Document &d) { return d.fps; },
            [](Document &d, float v) {
              const float before = d.fps;
              d.fps = v;
              media_fps_changed(d, before);
            }),
        def_float<Document>("gravity", "Gravity", "How hard gravity pulls dynamic bones down (by their weight)",
                            &Document::gravity, -100.0f, 100.0f),
        def_float<Document>("wind", "Wind", "How hard the wind pushes dynamic bones (all the same)",
                            &Document::wind, -100.0f, 100.0f),
        def_float_fn<Document>(
            "wind_direction", "Wind Direction", "The way the wind blows, in degrees (0: to the right)", -360.0f,
            360.0f, [](const Document &d) { return d.wind_direction * 180.0f / PI; },
            [](Document &d, float v) { d.wind_direction = v * PI / 180.0f; }),
        def_float<Document>("wind_gusts", "Gusts",
                            "How much gusts vary the wind's strength; 0 is steady",
                            &Document::wind_gusts, 0.0f, 2.0f),
        def_float<Document>("wind_gust_speed", "Gust Speed",
                            "How often gusts come: about every two seconds at 1",
                            &Document::wind_gust_speed, 0.05f, 10.0f),
        def_float<Document>("wind_turbulence", "Turbulence",
                            "A small, fast flutter on top of the wind, along it and across it",
                            &Document::wind_turbulence, 0.0f, 2.0f),
        def_int<Document>("simulation_start", "Simulation Start", "The frame bone dynamics start simulating from",
                          &Document::simulation_start, 1, 1048574),
        def_float_fn<Document>(
            "camera_zoom", "Zoom", "The camera's zoom: 2 shows half as much",
            0.001f, 10000.0f, [](const Document &d) { return camera_zoom(d); },
            [](Document &d, float v) { camera_set_zoom(d, v); }),
        def_float_fn<Document>(
            "camera_roll", "Roll", "The camera's turn about its centre, in degrees, counter-clockwise", -100000.0f,
            100000.0f, [](const Document &d) { return d.camera.rotation; },
            [](Document &d, float v) { document_camera(d).rotation = v; }),
        def_float<Document>("camera_passepartout", "Passepartout",
                            "How dark the canvas outside the camera's frame is in the viewport",
                            &Document::camera_passepartout, 0.0f, 1.0f),
        resolution_side("width", "Width", "Output width in pixels (with Linked, the height follows)", true),
        resolution_side("height", "Height", "Output height in pixels (with Linked, the width follows)", false),
        def_bool_fn<Document>(
            "resolution_linked", "Linked",
            "Keep width and height in proportion",
            [](const Document &d) { return d.resolution_linked; },
            [](Document &d, bool v) {
              d.resolution_linked = v;
              if (v) {
                d.resolution_aspect = float(d.width) / float(std::max(d.height, 1));
              }
            }),
        def_bool<Document>("render_transparent", "Transparent",
                           "Leave the background out of renders and exports",
                           &Document::render_transparent),
        def_enum<Document, RenderFormat>("render_format", "Format", "What Render Animation saves",
                                         &Document::render_format, {{"MP4", "Video (MP4)"}, {"PNG", "PNG Sequence"}}),
        def_bool<Document>("render_sound", "Sound", "Put the media layers' sound in the video",
                           &Document::render_sound),
        def_int<Document>("render_quality", "Render Quality",
                          "Stroke resolution in renders: pieces drawn per curve segment", &Document::render_quality,
                          1, 64),
        def_int<Document>("render_samples", "Render Samples",
                          "Anti-aliasing samples per pixel in renders (1, 2, 4, 8 or 16)", &Document::render_samples,
                          1, 16),
        [] {
          rna::PropertyRNA p = def_string<Document>(
              "action", "Action", "Action being edited in the timeline; empty means the mainline",
              &Document::action);
          /* Switching swaps the action's keys in. */
          p.set = [](void *data, const rna::Value &v) {
            document_set_action_by_name(*static_cast<Document *>(data), std::get<std::string>(v));
          };
          return p;
        }(),
        def_int_readonly<Document>("layer_count", "Layers", "Number of layers, including those inside groups",
                                   [](const Document &doc) { return int(document_layers_flat(doc).size()); }),
    };
    return s;
  }();
  return srna;
}

Text *document_text_find(Document &doc, const std::string &name)
{
  for (Text &text : doc.texts) {
    if (text.name == name) {
      return &text;
    }
  }
  return nullptr;
}

std::string document_text_unique_name(const Document &doc, const std::string &base)
{
  const auto taken = [&](const std::string &name) {
    for (const Text &text : doc.texts) {
      if (text.name == name) {
        return true;
      }
    }
    return false;
  };
  if (!base.empty() && !taken(base)) {
    return base;
  }
  const std::string stem = base.empty() ? "Text" : base;
  for (int i = 1;; i++) {
    char suffix[8];
    std::snprintf(suffix, sizeof(suffix), ".%03d", i);
    if (!taken(stem + suffix)) {
      return stem + suffix;
    }
  }
}

Text &document_text_add(Document &doc, const std::string &name, const std::string &body)
{
  doc.texts.push_back({document_text_unique_name(doc, name), body, ""});
  return doc.texts.back();
}

static void hash_mix(uint64_t &h, uint64_t v)
{
  h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
}

static void selection_hash_layers(const std::vector<Layer> &layers, uint64_t &h)
{
  for (const Layer &layer : layers) {
    hash_mix(h, layer.id);
    hash_mix(h, layer.selected ? 1 : 0);
    hash_mix(h, layer.active_bone);
    for (const Bone &b : layer.bones) {
      hash_mix(h, (b.selected ? 1 : 0) | (b.select_head ? 2 : 0) | (b.select_tail ? 4 : 0));
    }
    for (const MeshPoint &p : layer.drawing.points) {
      hash_mix(h, p.selected ? 1 : 0);
    }
    for (const Curve &curve : layer.drawing.curves) {
      for (const CurvePoint &cp : curve.points) {
        hash_mix(h, (cp.select_in ? 1 : 0) | (cp.select_out ? 2 : 0));
      }
    }
    selection_hash_layers(layer.children, h);
  }
}

uint64_t document_selection_hash(const Document &doc)
{
  uint64_t h = doc.active_layer;
  selection_hash_layers(doc.layers, h);
  hash_mix(h, doc.camera.selected ? 1 : 0);
  return h;
}

int document_play_first(const Document &doc)
{
  return doc.use_preview_range ? doc.frame_preview_start : doc.frame_start;
}

int document_play_last(const Document &doc)
{
  return std::max(document_play_first(doc), doc.use_preview_range ? doc.frame_preview_end : doc.frame_end);
}

int playback_frame_step(int current, int frames, bool reverse, bool loop, int first, int last, bool &r_stop)
{
  r_stop = false;
  last = std::max(first, last);
  const int length = last - first + 1;
  /* From before the start it plays from the start (in reverse, from past the end, from the end). From past the end, with
   * looping on, it begins again too: gone round by the frames past it, it started anywhere in the range. */
  if (frames > 0 && ((reverse ? current > last : current < first) || (loop && (current > last || current < first)))) {
    return reverse ? last : first;
  }
  int frame = current + (reverse ? -frames : frames);
  if (frame > last || frame < first) {
    if (loop) {
      frame = first + (((frame - first) % length) + length) % length;
    }
    else {
      frame = std::clamp(frame, first, last);
      r_stop = true;
    }
  }
  return frame;
}

}  // namespace oanim
