/* Media layer operators: adding a file (images, image sequences, video, sound), swapping a clip's
 * file, packing, finding missing files, and the clip edits the timeline makes (move, trim, slip,
 * split, delete). */

#include "ops/media_ops.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <tuple>

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "core/app_files.hh"
#include "core/log.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/media_layer.hh"
#include "editors/editors.hh"
#include "media/media.hh"
#include "ops/operator.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"

namespace oanim {

namespace fs = std::filesystem;

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

const char *media_file_pattern()
{
  return "png;jpg;jpeg;bmp;gif;tif;tiff;webp;heic;avif;mp4;m4v;mov;avi;wmv;mkv;webm;mpg;mpeg;mts;m2ts;3gp;"
         "wav;mp3;m4a;aac;wma;flac;aif;aiff";
}

std::string media_info_text(const MediaInfo &info)
{
  char text[160];
  switch (info.kind) {
    case MediaKind::Image:
      std::snprintf(text, sizeof(text), "Image, %d x %d", info.source_width, info.source_height);
      break;
    case MediaKind::Sequence:
      std::snprintf(text, sizeof(text), "Image sequence, %d x %d, %d images", info.source_width, info.source_height,
                    info.frame_count);
      break;
    case MediaKind::Video:
      std::snprintf(text, sizeof(text), "Video, %d x %d, %.3g fps, %.1f s%s", info.source_width, info.source_height,
                    info.fps, info.duration, info.has_audio ? ", with sound" : "");
      break;
    case MediaKind::Audio:
      std::snprintf(text, sizeof(text), "Sound, %.1f s", info.duration);
      break;
    default:
      return info.error.empty() ? std::string("Can't be read") : info.error;
  }
  return text;
}

Layer *media_target_layer(Context &C)
{
  if (!C.document) {
    return nullptr;
  }
  Document &doc = *C.document;
  if (op_has_arg(C, "layer")) {
    Layer *l = layer_find(doc, uint64_t(std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10)));
    return l && l->is_media() ? l : nullptr;
  }
  Layer *active = document_active_layer(doc);
  return active && active->is_media() ? active : nullptr;
}

static bool media_poll(Context &C)
{
  return media_target_layer(C) != nullptr;
}

/* The clip an operator works on: `clip` (its id), else the one at the current frame, else the
 * first selected one. */
static MediaClip *target_clip(Context &C, Layer &layer)
{
  if (op_has_arg(C, "clip")) {
    const uint64_t id = uint64_t(std::strtoull(op_arg(C, "clip").c_str(), nullptr, 10));
    for (MediaClip &c : layer.media.clips) {
      if (c.id == id) {
        return &c;
      }
    }
    return nullptr;
  }
  if (MediaClip *c = media_clip_at(layer, document_frame(*C.document))) {
    return c;
  }
  for (MediaClip &c : layer.media.clips) {
    if (c.selected) {
      return &c;
    }
  }
  return layer.media.clips.empty() ? nullptr : &layer.media.clips.front();
}

/* No filepath: in the window, ask for one and run again with it. */
static OpStatus ask_for_media(Context &C, const char *idname)
{
  if (C.wm->background) {
    report(ReportType::Error, std::string(idname) + " needs a filepath without a window");
    return OpStatus::Cancelled;
  }
  Context *ctx = &C;
  OpArgs args = C.op_args ? *C.op_args : OpArgs{};
  std::string folder;
  if (!C.wm->filepath.empty()) {
    folder = path_to_utf8(path_from_utf8(C.wm->filepath).parent_path());
  }
  file_dialog_open("Images, video and sound", media_file_pattern(),
                   [ctx, idname, args](const std::string &path) mutable {
                     args["filepath"] = path;
                     /* Run as from the viewport, so its options show in the ViewportActionPanel. */
                     const std::string area = ctx->area_type, drawing = ctx->drawing_area;
                     ctx->area_type = "Viewport";
                     ctx->drawing_area.clear();
                     operator_call(*ctx, idname, args);
                     ctx->area_type = area;
                     ctx->drawing_area = drawing;
                   },
                   folder);
  return OpStatus::Cancelled;
}

static bool readable(const std::string &path, bool sequence, MediaInfo *r_info)
{
  if (!text_is_utf8(path)) {
    /* (A name from an old disk or archive: a project can't hold it, so the picture would be gone once it is opened again.) */
    report(ReportType::Error, "Can't add a file whose name or folder has letters this computer can't read: rename it first");
    return false;
  }
  *r_info = media_probe(path, sequence);
  if (!r_info->ok()) {
    report(ReportType::Error, "Can't add " + path + ": " + r_info->error);
    return false;
  }
  return true;
}

static void add_operator(const char *idname, const char *name, const char *description,
                         std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec,
                         std::vector<OpProperty> props = {})
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  ot.poll = std::move(poll);
  ot.exec = std::move(exec);
  ot.props = std::move(props);
  operators().add(std::move(ot));
}

/* Splits `layer`'s clip covering `frame` there (a clip starting on it isn't split). Returns the
 * part from `frame` on, or null. */
static MediaClip *split_at(Document &doc, Layer &layer, int frame)
{
  for (size_t i = 0; i < layer.media.clips.size(); i++) {
    MediaClip c = layer.media.clips[i];
    if (frame > c.start && frame < c.start + c.length) {
      MediaClip right = c;
      right.id = layer.media.next_clip_id++;
      right.start = frame;
      right.length = c.start + c.length - frame;
      media_clip_in_cut(doc, right, double(frame - c.start));
      right.selected = false;
      layer.media.clips[i].length = frame - c.start;
      layer.media.clips.insert(layer.media.clips.begin() + long(i) + 1, right);
      return &layer.media.clips[i + 1];
    }
  }
  return nullptr;
}

void media_operators_register()
{
  /* Add Media: a Media layer above the active one, its clip as long as the file (a still image: to
   * the end of the frame range). A Guide at half opacity, fitted to the camera, unless asked. */
  add_operator(
      "media.add", "Add Media",
      "Add an image, sequence, video or sound as a Media layer (not rendered)",
      [](Context &C) { return C.document != nullptr; },
      [](Context &C) {
        const std::string path = op_arg(C, "filepath");
        if (path.empty()) {
          return ask_for_media(C, "media.add");
        }
        Document &doc = *C.document;
        /* A numbered image ("walk_0001.png" with siblings) is a sequence unless asked otherwise. */
        const bool sequence = op_has_arg(C, "sequence") ? op_arg_bool(C, "sequence")
                                                        : !media_sequence_files(path).empty();
        MediaInfo info;
        if (!readable(path, sequence, &info)) {
          return OpStatus::Cancelled;
        }
        const int start = media_clip_start_held(op_arg_int(C, "frame_start", 1));
        /* Named after the file ("walk"), numbered only when that name is taken ("walk 1"). */
        std::string name = path_to_utf8(path_from_utf8(path).stem());
        const std::vector<const Layer *> flat = document_layers_flat(doc);
        if (std::any_of(flat.begin(), flat.end(), [&](const Layer *l) { return l->name == name; })) {
          name = document_layer_unique_name(doc, name);
        }
        Layer &layer = document_add_layer(doc, LayerType::Media, name);
        const bool picture = info.kind != MediaKind::Audio;
        layer.render_visible = !(op_has_arg(C, "guide") ? op_arg_bool(C, "guide") : true);
        const std::string fit = op_arg(C, "fit", "FIT");
        layer.media.fit = fit == "FILL" ? MediaFit::Fill : fit == "STRETCH" ? MediaFit::Stretch
                          : fit == "ORIGINAL"                               ? MediaFit::Original
                                                                            : MediaFit::Fit;
        layer.opacity = std::clamp(op_arg_float(C, "opacity", picture ? 0.5f : 1.0f), 0.0f, 1.0f);
        layer.media.clips.push_back(media_clip_new(doc, layer, path, sequence, start));
        /* Sound starts decoding now, to be ready when it plays. */
        if (info.has_audio) {
          media_sound(path);
        }
        const MediaClip &clip = layer.media.clips.back();
        char frames[96];
        std::snprintf(frames, sizeof(frames), ": frames %d to %d", clip.start, clip.start + clip.length - 1);
        report(ReportType::Info, "Added " + layer.name + " (" + media_info_text(info) + ")" + frames);
        /* Its settings, in view. */
        C.wm->properties_tab_request = 8;
        animation_sync(doc);
        return OpStatus::Finished;
      },
      {OpProperty{"frame_start", "Start Frame", "The frame it starts on", OpProperty::Kind::Int, {}, "1",
                  float(MEDIA_CLIP_EARLIEST), 1048574.0f, 1.0f},
       OpProperty{"fit",
                  "Fit",
                  "How the picture sits in the camera's frame",
                  OpProperty::Kind::Enum,
                  {{"FIT", "Fit"}, {"FILL", "Fill"}, {"STRETCH", "Stretch"}, {"ORIGINAL", "Original Size"}},
                  "FIT"},
       OpProperty{"opacity", "Opacity", "How opaque the picture is (half, to draw over it)", OpProperty::Kind::Float,
                  {}, "0.5", 0.0f, 1.0f, 0.01f},
       OpProperty{"guide", "Guide", "Show it while you work, never in renders", OpProperty::Kind::Bool, {}, "1"}});

  /* Fit to Camera Frame (right-click on a Media layer in the viewport): the picture laid over the camera's
   * frame as it is now, wherever the camera has gone, zoomed or turned: the layer's position, rotation
   * and scale set so it lands there (through the groups and bones above it), sized by fit=. */
  add_operator(
      "media.fit_to_camera", "Fit to Camera Frame",
      "Fit the active Media layer to the camera's frame",
      [](Context &C) {
        const Layer *l = media_target_layer(C);
        return l && !l->locked;
      },
      [](Context &C) {
        Document &doc = *C.document;
        Layer &layer = *media_target_layer(C);
        const std::string fit = op_arg(C, "fit", "FIT");
        layer.media.fit = fit == "FILL" ? MediaFit::Fill : fit == "STRETCH" ? MediaFit::Stretch : MediaFit::Fit;
        /* The picture is laid out in the camera's frame at zoom 1 (media_quad), in the layer's space: the
         * layer's own transform takes it to the camera's frame now. */
        const Transform2D frame = camera_to_frame(doc).inverted();
        /* (Flat, its own transform can't be taken out of the layer's place.) */
        if (std::fabs(layer.scale.x * layer.scale.y) < 1e-9f) {
          layer.scale = {1.0f, 1.0f};
        }
        const Transform2D parent = layer_world_transform(doc, layer.id) * layer.local_transform().inverted();
        const Transform2D local = parent.inverted() * frame;
        const float sx = std::sqrt(local.a * local.a + local.b * local.b);
        float rotation = std::atan2(local.b, local.a) * 180.0f / PI;
        rotation += 360.0f * std::round((layer.rotation - rotation) / 360.0f);
        layer.position = {local.tx, local.ty};
        layer.rotation = rotation;
        layer.scale = {sx, sx > 1e-9f ? (local.a * local.d - local.b * local.c) / sx : 1.0f};
        return OpStatus::Finished;
      },
      {OpProperty{"fit",
                  "Fit",
                  "How the picture fills the camera's frame",
                  OpProperty::Kind::Enum,
                  {{"FIT", "Fit"}, {"FILL", "Fill"}, {"STRETCH", "Stretch"}},
                  "FIT"}});

  /* Replace: the clip's file swapped for another, its timing kept. */
  add_operator(
      "media.replace", "Replace Media", "Show another file in the clip at the current frame, keeping its timing",
      media_poll, [](Context &C) {
        const std::string path = op_arg(C, "filepath");
        if (path.empty()) {
          return ask_for_media(C, "media.replace");
        }
        Layer &layer = *media_target_layer(C);
        MediaClip *clip = target_clip(C, layer);
        const bool sequence = op_has_arg(C, "sequence") ? op_arg_bool(C, "sequence") : !media_sequence_files(path).empty();
        MediaInfo info;
        if (!clip || !readable(path, sequence, &info)) {
          return OpStatus::Cancelled;
        }
        clip->filepath = path;
        clip->sequence = sequence;
        clip->packed.clear();
        if (sequence) {
          clip->timing = MediaTiming::FrameByFrame;
        }
        report(ReportType::Info, "Now showing " + path + " (" + media_info_text(info) + ")");
        return OpStatus::Finished;
      });

  /* Replace from Playhead: the source changes part way through: a new clip from the current frame
   * on, as long as its file, over what was there. */
  /* A clip of `filepath` from `frame` (the current one by default) on, as long as its file, over
   * what was there (the clip it lands in ends there); it becomes the picked clip. */
  const auto clip_from_frame = [](const char *idname) {
    return [idname](Context &C) {
      const std::string path = op_arg(C, "filepath");
      if (path.empty()) {
        return ask_for_media(C, idname);
      }
      Document &doc = *C.document;
      Layer &layer = *media_target_layer(C);
      const bool sequence = op_has_arg(C, "sequence") ? op_arg_bool(C, "sequence") : !media_sequence_files(path).empty();
      MediaInfo info;
      if (!readable(path, sequence, &info)) {
        return OpStatus::Cancelled;
      }
      const int frame = std::max(op_arg_int(C, "frame", document_frame(doc)), 1);
      split_at(doc, layer, frame);
      MediaClip clip = media_clip_new(doc, layer, path, sequence, frame);
      for (MediaClip &c : layer.media.clips) {
        c.selected = false;
      }
      clip.selected = true;
      const uint64_t id = clip.id;
      layer.media.clips.push_back(clip);
      media_clips_tidy(doc, layer, id);
      if (info.has_audio) {
        media_sound(path);
      }
      return OpStatus::Finished;
    };
  };
  add_operator("media.replace_from_frame", "Replace from Current Frame",
               "Show another file from the current frame on", media_poll,
               clip_from_frame("media.replace_from_frame"));
  /* A file dropped on a Media layer's row in the timeline: a clip of it in that layer, where it lands. */
  add_operator("media.clip_add", "Add Clip",
               "Add a file to the Media layer as a clip starting on a frame", media_poll,
               clip_from_frame("media.clip_add"));

  add_operator(
      "media.reload", "Reload Media", "Read the layer's files again (after changing them in another program)",
      media_poll, [](Context &C) {
        media_packed_look_again();
        for (const MediaClip &c : media_target_layer(C)->media.clips) {
          media_reload(media_clip_file(c));
        }
        return OpStatus::Finished;
      });
  /* Nothing in the document changes: no undo step for it. */
  if (OperatorType *ot = const_cast<OperatorType *>(operators().find("media.reload"))) {
    ot->flag = OPTYPE_REGISTER;
  }

  /* Pack: a copy of each file kept inside the .oanim, so it travels with it. */
  add_operator(
      "media.pack", "Pack Media", "Store the layer's files inside the .oanim, so it opens anywhere",
      media_poll, [](Context &C) {
        int packed = 0;
        for (MediaClip &c : media_target_layer(C)->media.clips) {
          if (!c.packed.empty() || c.sequence) {
            continue;
          }
          std::string error;
          const std::string id = media_pack_file(c.filepath, &error);
          if (id.empty()) {
            report(ReportType::Error, error);
            continue;
          }
          c.packed = id;
          packed++;
        }
        if (packed == 0) {
          report(ReportType::Warning, "Nothing to pack (image sequences stay linked)");
          return OpStatus::Cancelled;
        }
        return OpStatus::Finished;
      });

  /* Unpack: back to the file on disk; one that is gone is written out beside the .oanim. */
  add_operator(
      "media.unpack", "Unpack Media", "Use the files on disk again instead of the copies inside the .oanim",
      media_poll, [](Context &C) {
        int unpacked = 0;
        for (MediaClip &c : media_target_layer(C)->media.clips) {
          if (c.packed.empty()) {
            continue;
          }
          std::error_code ec;
          if (!fs::is_regular_file(path_from_utf8(c.filepath), ec)) {
            const std::string *bytes = media_packed_bytes(c.packed);
            if (!bytes) {
              continue;
            }
            const fs::path folder = C.wm->filepath.empty() ? fs::temp_directory_path(ec) / "OpenAnimate"
                                                           : path_from_utf8(C.wm->filepath).parent_path() / "media";
            fs::create_directories(folder, ec);
            /* Another file of its name there is left alone: this one goes beside it, numbered. */
            const fs::path name = path_from_utf8(media_packed_name(c.packed));
            const auto holds = [&](const fs::path &at) {
              std::ifstream in(at, std::ios::binary);
              return in && std::string(std::istreambuf_iterator<char>(in), {}) == *bytes;
            };
            fs::path file = folder / name;
            for (int n = 2; fs::exists(file, ec) && !holds(file); n++) {
              file = folder / name.stem();
              file += " " + std::to_string(n);
              file += name.extension();
            }
            if (!holds(file)) {
              std::ofstream out(file, std::ios::binary | std::ios::trunc);
              out.write(bytes->data(), std::streamsize(bytes->size()));
              out.close();
              if (!out) {
                report(ReportType::Error, "Can't write " + path_to_utf8(file) + ": it stays packed");
                continue;
              }
            }
            c.filepath = path_to_utf8(file);
            report(ReportType::Info, "Wrote " + c.filepath);
          }
          c.packed.clear();
          unpacked++;
        }
        return unpacked > 0 ? OpStatus::Finished : OpStatus::Cancelled;
      });

  /* Locate: a missing file found by hand; any other missing file in that folder is found with it
   * (Premiere's "relink others automatically"). */
  add_operator(
      "media.locate", "Locate Missing File",
      "Point the clip at where its file is now", media_poll,
      [](Context &C) {
        const std::string path = op_arg(C, "filepath");
        if (path.empty()) {
          return ask_for_media(C, "media.locate");
        }
        Document &doc = *C.document;
        Layer &layer = *media_target_layer(C);
        MediaClip *clip = target_clip(C, layer);
        MediaInfo info;
        if (!clip || !readable(path, clip->sequence, &info)) {
          return OpStatus::Cancelled;
        }
        /* Every clip of that file: the halves of one cut in two, copies on other layers. */
        const std::string was = clip->filepath;
        for (Layer *l : media_layers(doc)) {
          for (MediaClip &c : l->media.clips) {
            if (&c == clip || (c.filepath == was && c.sequence == clip->sequence && media_clip_missing(c))) {
              c.filepath = path;
              c.packed.clear();
            }
          }
        }
        const int more = media_relink_moved(doc, was, path);
        const int left = media_missing_count(doc);
        std::string text = "Found " + path_to_utf8(path_from_utf8(path).filename());
        if (more > 0) {
          text += " and " + std::to_string(more) + " more missing file" + (more == 1 ? "" : "s");
        }
        if (left > 0) {
          text += "; " + std::to_string(left) + " still missing";
        }
        report(ReportType::Info, text);
        return OpStatus::Finished;
      });

  /* A clip's timing, as the timeline's drags set it: Start (slide), Length and Start together (trim)
   * and In (slip); what it lands on is overwritten. */
  add_operator(
      "media.clip_set", "Change Clip", "Set a clip's start, length, In point, end or timing", media_poll,
      [](Context &C) {
        Document &doc = *C.document;
        Layer &layer = *media_target_layer(C);
        MediaClip *clip = target_clip(C, layer);
        if (!clip) {
          return OpStatus::Cancelled;
        }
        /* Picked in the timeline, as a click there does. */
        if (op_has_arg(C, "select")) {
          clip->selected = op_arg_bool(C, "select");
        }
        clip->start = media_clip_start_held(op_arg_int(C, "start", clip->start));
        clip->length = std::max(op_arg_int(C, "length", clip->length), 1);
        if (op_has_arg(C, "in_point")) {
          /* (nan or inf, as op_arg_float refuses them: the In as it was.) */
          if (const double in = std::strtod(op_arg(C, "in_point").c_str(), nullptr); std::isfinite(in)) {
            clip->in = std::max(in, 0.0);
            clip->loop_in = -1.0;
          }
        }
        const std::string end = op_arg(C, "end");
        if (!end.empty()) {
          clip->end = end == "LOOP" ? MediaEnd::Loop : end == "HIDE" ? MediaEnd::Hide : MediaEnd::Hold;
        }
        const std::string timing = op_arg(C, "timing");
        if (!timing.empty() && !clip->sequence) {
          /* Still covering the same part of the file: its length follows the new speed (unless given). */
          const double before = media_clip_file_frames(doc, *clip);
          clip->timing = timing == "FRAME_BY_FRAME" ? MediaTiming::FrameByFrame : MediaTiming::RealTime;
          const double after = media_clip_file_frames(doc, *clip);
          if (!op_has_arg(C, "length") && before > 0.0) {
            clip->length = std::max(1, int(std::lround(double(clip->length) * after / before)));
          }
        }
        media_clips_tidy(doc, layer, clip->id);
        return OpStatus::Finished;
      });

  /* What a drag in the timeline does (see media_clips_drag): kind MOVE (to `start`), TRIM_START (its
   * start to `start`) or TRIM_END (its length to `length`); `magnet` as holding Ctrl. */
  add_operator(
      "media.clip_drag", "Drag Clip",
      "Move or trim a clip (magnet: the other clips make way)",
      media_poll, [](Context &C) {
        Document &doc = *C.document;
        Layer &layer = *media_target_layer(C);
        MediaClip *clip = target_clip(C, layer);
        if (!clip) {
          return OpStatus::Cancelled;
        }
        const std::string kind_id = op_arg(C, "kind", "MOVE");
        const MediaDragKind kind = kind_id == "TRIM_START" ? MediaDragKind::TrimStart
                                   : kind_id == "TRIM_END" ? MediaDragKind::TrimEnd
                                                           : MediaDragKind::Move;
        const bool magnet = op_arg_bool(C, "magnet");
        const std::vector<MediaClip> before = layer.media.clips;
        const MediaClip o = *clip;
        int lowest = MEDIA_CLIP_EARLIEST, highest = INT32_MAX / 2;
        media_clip_drag_bounds(before, o.id, kind, magnet, &lowest, &highest);
        MediaClip dragged = o;
        const int end = o.start + o.length;
        if (kind == MediaDragKind::Move) {
          dragged.start = media_clip_start_held(op_arg_int(C, "start", o.start));
        }
        else if (kind == MediaDragKind::TrimStart) {
          const MediaInfo info = media_clip_info(o);
          const double rate = media_clip_rate(doc, o);
          const int earliest =
              info.kind == MediaKind::Image ? MEDIA_CLIP_EARLIEST : o.start - int(std::floor(o.in * rate + 1e-6));
          const int s = std::clamp(op_arg_int(C, "start", o.start), std::min(std::max(earliest, lowest), end - 1), end - 1);
          dragged.start = s;
          dragged.length = end - s;
          if (info.kind != MediaKind::Image) {
            media_clip_in_cut(doc, dragged, double(s - o.start));
          }
        }
        else {
          const int e = std::clamp(o.start + op_arg_int(C, "length", o.length), o.start + 1,
                                   std::max(highest, o.start + 1));
          dragged.length = e - o.start;
        }
        std::vector<MediaClip> placed;
        if (!media_clips_drag(before, dragged, kind, magnet, placed)) {
          report(ReportType::Warning, "Can't drop a clip on another: use the magnet (Ctrl) to push the others along");
          return OpStatus::Cancelled;
        }
        layer.media.clips = std::move(placed);
        return OpStatus::Finished;
      });

  add_operator(
      "media.clip_split", "Split Clip", "Cut the clip at the current frame into two", media_poll, [](Context &C) {
        Document &doc = *C.document;
        return split_at(doc, *media_target_layer(C), op_arg_int(C, "frame", document_frame(doc))) ? OpStatus::Finished
                                                                                                 : OpStatus::Cancelled;
      });

  /* Alt G / Alt R / Alt S on an active Media layer: its Location, Rotation or Scale cleared, as
   * any object's can be (keyed away from frame 0, as any edit). */
  for (const auto &[idname, name, what] :
       {std::tuple{"layer.clear_location", "Clear Location", 0}, std::tuple{"layer.clear_rotation", "Clear Rotation", 1},
        std::tuple{"layer.clear_scale", "Clear Scale", 2}})
  {
    const int kind = what;
    add_operator(
        idname, name,
        kind == 0   ? "Put the active Media layer back at the centre (Location 0, 0)"
        : kind == 1 ? "Turn the active Media layer back upright (Rotation 0)"
                    : "Give the active Media layer back its own size (Scale 1, 1)",
        [](Context &C) {
          const Layer *l = media_target_layer(C);
          return l && !l->locked;
        },
        [kind](Context &C) {
          Layer &l = *media_target_layer(C);
          const Layer before = l;
          /* Amount: part of the way; X and Y: only along those. */
          const float a = std::clamp(op_arg_float(C, "amount", 1.0f), 0.0f, 1.0f);
          const bool along_x = op_arg(C, "x", "1") == "1", along_y = op_arg(C, "y", "1") == "1";
          if (kind == 0) {
            l.position = {along_x ? l.position.x * (1.0f - a) : l.position.x,
                          along_y ? l.position.y * (1.0f - a) : l.position.y};
          }
          else if (kind == 1) {
            l.rotation *= 1.0f - a;
          }
          else {
            l.scale = {along_x ? l.scale.x + (1.0f - l.scale.x) * a : l.scale.x,
                       along_y ? l.scale.y + (1.0f - l.scale.y) * a : l.scale.y};
          }
          const bool changed = l.position.x != before.position.x || l.position.y != before.position.y ||
                               l.rotation != before.rotation || l.scale.x != before.scale.x ||
                               l.scale.y != before.scale.y;
          return changed ? OpStatus::Finished : OpStatus::Cancelled;
        },
        kind == 1 ? std::vector<OpProperty>{op_float_property("amount", "Amount", "How much of it goes: 1 all of it",
                                                              "1", 0.0f, 1.0f, 0.01f)}
                  : std::vector<OpProperty>{op_float_property("amount", "Amount", "How much of it goes: 1 all of it",
                                                              "1", 0.0f, 1.0f, 0.01f),
                                            op_bool_property("x", "X", "Along x", "1"),
                                            op_bool_property("y", "Y", "Along y", "1")});
  }

  /* X or Delete over the timeline while clips are picked there (before the keys' Delete, which takes
   * the key otherwise): the picked clips go of every Media layer whose clips show there (one picked before
   * another layer was shown is out of sight). */
  add_operator(
      "media.clips_delete_selected", "Delete Clips", "Delete the clips picked in the timeline",
      [](Context &C) {
        std::vector<Layer *> picked = C.document ? media_layers(*C.document) : std::vector<Layer *>();
        std::erase_if(picked, [](const Layer *l) {
          return std::none_of(l->media.clips.begin(), l->media.clips.end(), [](const MediaClip &c) { return c.selected; });
        });
        if (picked.empty()) {
          return false;
        }
        const std::set<uint64_t> shown = timeline_media_layers_shown(C);
        std::erase_if(picked, [&](const Layer *l) { return !shown.contains(l->id); });
        return !picked.empty() && !picked.front()->locked;
      },
      [](Context &C) {
        int deleted = 0;
        const std::set<uint64_t> shown = timeline_media_layers_shown(C);
        for (Layer *l : media_layers(*C.document)) {
          if (l->locked || !shown.contains(l->id)) {
            continue;
          }
          std::vector<MediaClip> &clips = l->media.clips;
          const size_t before = clips.size();
          clips.erase(std::remove_if(clips.begin(), clips.end(), [](const MediaClip &c) { return c.selected; }),
                      clips.end());
          deleted += int(before - clips.size());
        }
        C.undo_name = deleted == 1 ? "Delete Clip" : "Delete Clips";
        return deleted > 0 ? OpStatus::Finished : OpStatus::Cancelled;
      });

  add_operator(
      "media.clip_delete", "Delete Clip", "Remove the selected clips",
      media_poll, [](Context &C) {
        Layer &layer = *media_target_layer(C);
        std::vector<MediaClip> &clips = layer.media.clips;
        const size_t before = clips.size();
        if (!op_has_arg(C, "clip") && std::any_of(clips.begin(), clips.end(), [](const MediaClip &c) { return c.selected; })) {
          clips.erase(std::remove_if(clips.begin(), clips.end(), [](const MediaClip &c) { return c.selected; }), clips.end());
        }
        else if (MediaClip *c = target_clip(C, layer)) {
          const uint64_t id = c->id;
          clips.erase(std::remove_if(clips.begin(), clips.end(), [id](const MediaClip &k) { return k.id == id; }),
                      clips.end());
        }
        return clips.size() < before ? OpStatus::Finished : OpStatus::Cancelled;
      });
}

}  // namespace oanim
