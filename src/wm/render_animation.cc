#include "wm/render_animation.hh"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <future>
#include <memory>
#include <vector>

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "core/app_files.hh"
#include "core/log.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/media_layer.hh"
#include "editors/ui.hh"
#include "gpu/scene_renderer.hh"
#include "media/media.hh"
#include "media/video_write.hh"
#include "text/text_layer.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"
#include "wm/bug_report.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"

namespace oanim {

namespace {

/* PNGs being packed and written at once, each on a thread of its own. */
constexpr size_t PNGS_AT_ONCE = 4;
/* How long each pass of the main loop renders for (at least one frame). */
constexpr double STEP_MS = 40.0;

struct Render {
  std::unique_ptr<Document> doc;
  RenderAnimation options;
  std::unique_ptr<VideoWriter> video;
  std::vector<std::future<std::string>> pngs;
  int at = 0;
  uint64_t started_ns = 0;
};

struct State {
  std::unique_ptr<Render> render;
  std::unique_ptr<SceneRenderer> renderer;
  RenderAnimationStatus last;
  std::string summary;
  bool window = false;
  /* A folder that holds frames of the same names: asked about first. */
  RenderAnimation replace;
  int replace_count = 0;
} g;

std::filesystem::path path_of(const std::string &path)
{
  return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

std::string utf8_of(const std::filesystem::path &path)
{
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

int frames_there(const RenderAnimation &options)
{
  int count = 0;
  std::error_code ec;
  for (int f = options.frame_first; f <= options.frame_last; f++) {
    count += std::filesystem::exists(path_of(render_animation_png_path(options.path, options.name, f)), ec) ? 1 : 0;
  }
  return count;
}

/* Waits for the PNGs being written until only `keep` are. The first one's error. */
std::string pngs_wait(Render &r, size_t keep)
{
  std::string error;
  while (r.pngs.size() > keep) {
    const std::string one = r.pngs.front().get();
    r.pngs.erase(r.pngs.begin());
    error = error.empty() ? one : error;
  }
  return error;
}

std::string png_write(std::vector<uint8_t> rgba, int width, int height, std::string path)
{
  SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, rgba.data(), width * 4);
  const bool saved = surface && SDL_SavePNG(surface, path.c_str());
  const std::string error = saved ? std::string() : "Could not save " + path + ": " + SDL_GetError();
  SDL_DestroySurface(surface);
  return error;
}

void ended(const std::string &error)
{
  Render &r = *g.render;
  if (!error.empty()) {
    g.last.error = error;
    report(ReportType::Error, error);
  }
  else {
    char text[96];
    std::snprintf(text, sizeof(text), "Rendered %d %s in %.1f s", r.at, r.at == 1 ? "frame" : "frames",
                  double(SDL_GetTicksNS() - r.started_ns) * 1e-9);
    g.summary = text;
    g.last.saved = r.options.png ? render_animation_png_path(r.options.path, r.options.name, r.options.frame_first)
                                 : r.options.path;
    report(ReportType::Info, g.summary + " to " + g.last.saved);
  }
  g.last.running = false;
  g.render.reset();
}

/* One frame worked out, drawn and handed to its file. */
std::string frame_render(Render &r)
{
  Document &doc = *r.doc;
  const int frame = r.options.frame_first + r.at;
  /* Frame 0 as the animation starts there, with its pose. */
  doc.frame_current = document_frame_played(doc, frame);
  animation_sync(doc);
  document_sync_materials(doc);
  document_sync_text(doc);
  /* The renderer keeps what it made of each layer till its revision changes. */
  document_touch_all(doc);
  const int width = std::max(doc.width, 1), height = std::max(doc.height, 1);
  const float scale = float(height) * 0.5f;
  const Transform2D to_pixels = Transform2D{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f} *
                                camera_to_frame(doc);
  g.renderer->set_clear_background(r.options.png && r.options.transparent);
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  if (g.renderer->render(doc, width, height, to_pixels, doc.render_quality, doc.render_samples, &doc.background) == 0 ||
      !g.renderer->read_pixels_straight(rgba, &w, &h))
  {
    return "Could not render frame " + std::to_string(frame);
  }
  if (r.options.png) {
    const std::string error = pngs_wait(r, PNGS_AT_ONCE - 1);
    r.pngs.push_back(std::async(std::launch::async, png_write, std::move(rgba), w, h,
                                render_animation_png_path(r.options.path, r.options.name, frame)));
    r.at++;
    return error;
  }
  /* The sound from this frame's start to the next one's, to the sample. */
  const double fps = std::max(double(doc.fps), 1.0);
  const auto sample_at = [&](int f) { return std::llround(double(f) / fps * MEDIA_AUDIO_RATE); };
  const long long from = sample_at(r.at);
  std::vector<float> sound;
  if (r.options.sound) {
    sound.resize(size_t(sample_at(r.at + 1) - from) * 2, 0.0f);
    media_mix(doc, double(r.options.frame_first) / fps + double(from) / MEDIA_AUDIO_RATE, sound.size() / 2,
              sound.data());
  }
  std::string error;
  r.video->frame(rgba.data(), sound.empty() ? nullptr : sound.data(), sound.size() / 2, &error);
  r.at++;
  return error;
}

}  // namespace

RenderAnimation render_animation_from_document(const Context &C)
{
  const Document &doc = *C.document;
  RenderAnimation o;
  o.name = doc.name;
  if ((o.name.empty() || o.name == "Untitled") && !C.wm->filepath.empty()) {
    o.name = utf8_of(path_of(C.wm->filepath).stem());
  }
  o.png = doc.render_format == RenderFormat::Png;
  o.sound = doc.render_sound;
  o.transparent = doc.render_transparent;
  o.frame_first = document_play_first(doc);
  o.frame_last = document_play_last(doc);
  return o;
}

std::string render_animation_png_path(const std::string &path, const std::string &document_name, int frame)
{
  std::filesystem::path folder = path_of(path);
  std::string name = name_for_file(document_name);
  if (SDL_strcasecmp(utf8_of(folder.extension()).c_str(), ".png") == 0) {
    name = utf8_of(folder.stem());
    folder = folder.parent_path();
  }
  char number[24];
  std::snprintf(number, sizeof(number), "_%04d.png", frame);
  return utf8_of((folder / path_of(name + number)).make_preferred());
}

void render_animation_window_open()
{
  g.window = true;
  g.replace_count = 0;
  if (!g.render) {
    g.last = RenderAnimationStatus();
  }
}

bool render_animation_start(Context &C, const RenderAnimation &options, std::string *r_error)
{
  if (g.render) {
    *r_error = "An animation is already rendering";
    return false;
  }
  auto made = std::make_unique<Render>();
  made->options = options;
  made->options.frame_first = std::max(options.frame_first, 0);
  made->options.frame_last = std::max(options.frame_last, made->options.frame_first);
  made->doc = std::make_unique<Document>(*C.document);
  Document &doc = *made->doc;
  /* Every frame worked out from its keys, the one shown as well: an edit not keyed there would be in its picture alone. */
  animation_record(doc);
  doc.evaluated_frame = FRAME_NONE;
  if (options.png) {
    const std::filesystem::path folder = path_of(render_animation_png_path(options.path, options.name, 0)).parent_path();
    std::error_code ec;
    if (!folder.empty()) {
      std::filesystem::create_directories(folder, ec);
    }
    if (ec) {
      *r_error = "Could not make the folder " + utf8_of(folder);
      return false;
    }
  }
  else {
    made->options.sound = options.sound && media_has_sound(doc);
    if (made->options.sound) {
      /* All of it decoded first: what is still decoding mixes as silence. */
      for (const Layer *l : media_layers(doc)) {
        for (const MediaClip &c : l->media.clips) {
          if (!media_clip_missing(c) && media_clip_info(c).has_audio) {
            media_sound(media_clip_file(c), true);
          }
        }
      }
    }
    made->video = VideoWriter::open(options.path, std::max(doc.width, 1), std::max(doc.height, 1), double(doc.fps),
                                    made->options.sound, r_error);
    if (!made->video) {
      return false;
    }
  }
  if (!g.renderer) {
    g.renderer = std::make_unique<SceneRenderer>();
  }
  made->started_ns = SDL_GetTicksNS();
  g.last = RenderAnimationStatus();
  g.last.running = true;
  g.last.total = made->options.frame_last - made->options.frame_first + 1;
  g.render = std::move(made);
  g.replace_count = 0;
  g.window = true;
  return true;
}

void render_animation_cancel()
{
  if (!g.render) {
    return;
  }
  pngs_wait(*g.render, 0);
  report(ReportType::Info, "Render Animation cancelled" +
                               (g.render->options.png ? ": " + std::to_string(g.render->at) + " frames saved"
                                                      : std::string()));
  g.render.reset();
  g.last = RenderAnimationStatus();
}

bool render_animation_step()
{
  if (!g.render) {
    return false;
  }
  Render &r = *g.render;
  const uint64_t began = SDL_GetTicksNS();
  do {
    std::string error = frame_render(r);
    g.last.done = r.at;
    if (error.empty() && r.at >= g.last.total) {
      if (r.options.png) {
        error = pngs_wait(r, 0);
      }
      else {
        r.video->finish(&error);
      }
      ended(error);
      return false;
    }
    if (!error.empty()) {
      pngs_wait(r, 0);
      ended(error);
      return false;
    }
  } while (double(SDL_GetTicksNS() - began) * 1e-6 < STEP_MS);
  return true;
}

void render_animation_question_drop()
{
  g.replace_count = 0;
  g.replace = RenderAnimation();
}

void render_animation_free()
{
  render_animation_cancel();
  g.renderer.reset();
}

RenderAnimationStatus render_animation_status()
{
  return g.last;
}

/* --- The window --------------------------------------------------------------------------------------------- */

static void gap()
{
  ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
}

static void start_from_window(Context &C, const RenderAnimation &options)
{
  std::string error;
  if (!render_animation_start(C, options, &error)) {
    g.last = RenderAnimationStatus();
    g.last.error = error;
    report(ReportType::Error, error);
  }
}

/* `options`' frames into the folder picked, asked about first where it holds some of their names. */
static void folder_picked(Context &C, const RenderAnimation &options, const std::string &folder)
{
  RenderAnimation o = options;
  o.path = folder;
  g.replace_count = frames_there(o);
  if (g.replace_count > 0) {
    g.replace = o;
    return;
  }
  start_from_window(C, o);
}

int render_animation_question(Context &C, const std::string &folder)
{
  if (!folder.empty()) {
    folder_picked(C, render_animation_from_document(C), folder);
  }
  return g.replace_count;
}

static void ask_where(Context &C)
{
  Context *ctx = &C;
  const RenderAnimation options = render_animation_from_document(C);
  if (options.png) {
    file_dialog_folder([ctx, options](const std::string &folder) { folder_picked(*ctx, options, folder); });
    return;
  }
  file_dialog_save("MP4 videos", "mp4", name_for_file(options.name) + ".mp4", [ctx, options](const std::string &path) {
    RenderAnimation o = options;
    o.path = path;
    start_from_window(*ctx, o);
  });
}

static void progress_rows()
{
  const Render &r = *g.render;
  char text[96];
  ImGui::Text("Frame %d of %d", g.last.done, g.last.total);
  if (g.last.done > 0) {
    const double spent = double(SDL_GetTicksNS() - r.started_ns) * 1e-9;
    const int left = int(std::ceil(spent / g.last.done * (g.last.total - g.last.done)));
    std::snprintf(text, sizeof(text), "%d:%02d left", left / 60, left % 60);
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(text).x);
    ImGui::TextDisabled("%s", text);
  }
  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  ImGui::ProgressBar(float(g.last.done) / float(std::max(g.last.total, 1)),
                     ImVec2(-1.0f, std::round(ImGui::GetFrameHeight() * 0.5f)), "");
  ImGui::PopStyleColor();
  gap();
  if (ui_button("Cancel")) {
    render_animation_cancel();
  }
}

static void setup_rows(Context &C, bool *r_open)
{
  Document &doc = *C.document;
  const rna::PointerRNA ptr{C.document, &Document::rna()};
  const char *path = "oanim.data.document";
  if (ImGui::BeginTable("##settings", 2, ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.3f);
    ImGui::TableSetupColumn("field", ImGuiTableColumnFlags_WidthStretch, 0.7f);
    ui_prop(C, ptr, "render_format", path);
    if (doc.render_format == RenderFormat::Mp4 && media_has_sound(doc)) {
      ui_prop(C, ptr, "render_sound", path);
    }
    ImGui::EndTable();
  }
  const bool png = doc.render_format == RenderFormat::Png;
  gap();
  const int first = document_play_first(doc), last = document_play_last(doc);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextDisabled("Frames %d-%d%s, %.1f s, %d x %d", first, last, doc.use_preview_range ? " (Preview Range)" : "",
                      double(last - first + 1) / std::max(double(doc.fps), 1.0), doc.width, doc.height);
  if (!doc.action.empty()) {
    ImGui::TextDisabled("Renders the action being edited, %s.", doc.action.c_str());
  }
  if (!png && doc.render_transparent) {
    ImGui::TextDisabled("Video can't be transparent: the background color is used.");
  }
  if (!g.last.error.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::TextNotice));
    ImGui::TextUnformatted(g.last.error.c_str());
    ImGui::PopStyleColor();
  }
  ImGui::PopTextWrapPos();
  gap();
  if (ui_button("Render...")) {
    ask_where(C);
  }
  ImGui::SameLine();
  if (ui_button("Cancel")) {
    *r_open = false;
  }
}

void render_animation_window_draw(Context &C)
{
  if (!g.window) {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFrameHeight() * 16.0f, 0.0f), ImGuiCond_Always);
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  bool open = true;
  /* Rendering: closed by Cancel, not by accident. */
  if (ImGui::Begin("Render Animation", g.render ? nullptr : &open,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking))
  {
    if (g.render) {
      progress_rows();
    }
    else if (g.replace_count > 0) {
      ImGui::PushTextWrapPos(0.0f);
      ImGui::Text("%d of these frames are already in that folder.", g.replace_count);
      ImGui::PopTextWrapPos();
      gap();
      if (ui_button("Replace")) {
        g.replace_count = 0;
        start_from_window(C, g.replace);
      }
      ImGui::SameLine();
      if (ui_button("Back")) {
        g.replace_count = 0;
      }
    }
    else if (!g.last.saved.empty()) {
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextUnformatted(g.summary.c_str());
      ImGui::TextDisabled("%s", g.last.saved.c_str());
      ImGui::PopTextWrapPos();
      gap();
      if (ui_button("Show in Folder")) {
        reveal_in_explorer(g.last.saved);
      }
      ImGui::SameLine();
      if (ui_button("Close")) {
        open = false;
      }
    }
    else {
      setup_rows(C, &open);
    }
  }
  ImGui::End();
  g.window = open;
}

}  // namespace oanim
