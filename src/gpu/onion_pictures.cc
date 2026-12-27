#include "gpu/onion_pictures.hh"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <map>
#include <set>

#include "anim/animation.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "gpu/camera_image.hh"

namespace oanim {

namespace {

/* A ghost's picture, by its render's key (SceneRenderer::last_frame_key: everything it is drawn from, the view too). */
struct Picture {
  unsigned int texture = 0;
  int width = 0, height = 0;
  Transform2D to_document;
  float2 lo, hi;
  bool bounded = false;
  /* Drawn but for lines still being made in the background; `version` tells one drawn again from the last. */
  bool complete = false;
  uint64_t version = 0, used = 0;
};

struct Shared {
  std::map<uint64_t, Picture> pictures;
  std::set<const OnionPictures *> views;
  std::unique_ptr<SceneRenderer> renderer;
  uint64_t serial = 0;
  int drawn = 0;
  /* How long the last ghost took to make. */
  double last_ms = 0.0;
};

/* (Never freed: at exit the OpenGL context has gone first.) */
Shared &shared()
{
  static Shared *s = new Shared;
  return *s;
}

/* The pictures kept past those shown now. */
constexpr size_t PICTURES_BYTES = size_t(256) << 20;

uint64_t mixed(uint64_t h, uint64_t v)
{
  return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}

}  // namespace

int onion_pictures_drawn()
{
  return shared().drawn;
}

void onion_pictures_free()
{
  Shared &s = shared();
  for (auto &[key, picture] : s.pictures) {
    camera_image_free(picture.texture);
  }
  s.pictures.clear();
  s.renderer.reset();
}

bool OnionPictures::View::operator==(const View &o) const
{
  return width == o.width && height == o.height && quality == o.quality && samples == o.samples && solid == o.solid &&
         solid_line_art == o.solid_line_art && overscan == o.overscan &&
         std::memcmp(&document_to_image, &o.document_to_image, sizeof(Transform2D)) == 0;
}

OnionPictures::OnionPictures()
{
  shared().views.insert(this);
}

OnionPictures::~OnionPictures()
{
  shared().views.erase(this);
  clear();
}

void OnionPictures::clear()
{
  camera_image_free(shown_.texture);
  shown_ = {};
  shown_frames_.clear();
  ghosts_.clear();
  layers_.clear();
  copy_.reset();
  stamp_ = 0;
}

bool OnionPictures::pending() const
{
  return std::any_of(ghosts_.begin(), ghosts_.end(), [](const Ghost &g) { return !g.made; });
}

bool OnionPictures::bounds(float2 *r_lo, float2 *r_hi) const
{
  bool any = false;
  for (const Ghost &g : ghosts_) {
    const auto it = shared().pictures.find(g.key);
    if (g.key == 0 || it == shared().pictures.end() || !it->second.bounded) {
      continue;
    }
    const Picture &p = it->second;
    *r_lo = any ? float2(std::min(r_lo->x, p.lo.x), std::min(r_lo->y, p.lo.y)) : p.lo;
    *r_hi = any ? float2(std::max(r_hi->x, p.hi.x), std::max(r_hi->y, p.hi.y)) : p.hi;
    any = true;
  }
  return any;
}

bool OnionPictures::make(Ghost &ghost)
{
  OANIM_PROFILE("onion_picture");
  Shared &s = shared();
  copy_->frame_current = ghost.at.frame;
  animation_evaluate(*copy_, ghost.at.frame);
  if (!s.renderer) {
    s.renderer = std::make_unique<SceneRenderer>();
  }
  SceneRenderer &r = *s.renderer;
  r.set_interactive(true);
  r.set_layer_runs(false);
  r.set_show_guides(false);
  r.set_overscan(view_.overscan);
  r.set_solid(view_.solid, view_.solid_line_art);
  r.set_glaze_plain(view_.solid);
  r.set_local_view(*copy_, layers_);
  r.set_frame_cache([&s](uint64_t key) {
    const auto it = s.pictures.find(key);
    return it != s.pictures.end() && it->second.complete;
  });
  const unsigned int texture = r.render(*copy_, view_.width, view_.height, view_.document_to_image, view_.quality,
                                        view_.samples);
  r.set_frame_cache({});
  const uint64_t key = r.last_frame_key();
  if (texture == 0 && !r.last_cached()) {
    /* No OpenGL. */
    ghost.key = 0;
    return true;
  }
  ghost.key = key;
  Picture &p = s.pictures[key];
  p.used = ++s.serial;
  if (r.last_cached()) {
    return true;
  }
  s.drawn++;
  p.width = r.image_width();
  p.height = r.image_height();
  p.to_document = r.image_to_document();
  p.complete = r.complete();
  p.version = p.complete ? 0 : s.serial;
  p.bounded = r.content_bounds(*copy_, &p.lo, &p.hi) && p.lo.x <= p.hi.x;
  camera_image_view(texture, p.width, p.height, Transform2D(), p.width, p.height, CameraQuality::Fast, 0, p.texture);
  return p.complete;
}

void OnionPictures::lay(const Document &doc)
{
  Shared &s = shared();
  std::vector<const Ghost *> order;
  for (const Ghost &g : ghosts_) {
    if (g.key != 0 && g.made && s.pictures.contains(g.key)) {
      order.push_back(&g);
    }
  }
  std::stable_sort(order.begin(), order.end(),
                   [](const Ghost *a, const Ghost *b) { return a->at.distance > b->at.distance; });
  std::vector<int> frames;
  std::vector<CameraImageLayer> pictures;
  uint64_t look = 0x0a1055ull;
  for (const uint64_t id : layers_) {
    look = mixed(look, id);
  }
  for (const Ghost *g : order) {
    Picture &p = s.pictures[g->key];
    p.used = ++s.serial;
    const Color &c = g->at.after ? doc.onion_color_after : doc.onion_color_before;
    CameraImageLayer layer;
    layer.texture = p.texture;
    layer.look = {{c.r, c.g, c.b, doc.onion_tint}, c.a * onion_ghost_opacity(doc, g->at)};
    look = mixed(mixed(look, g->key), p.version);
    for (const float f : {layer.look.tint[0], layer.look.tint[1], layer.look.tint[2], layer.look.tint[3],
                          layer.look.opacity}) {
      look = mixed(look, std::bit_cast<uint32_t>(f));
    }
    pictures.push_back(layer);
    frames.push_back(g->at.frame);
  }
  shown_frames_ = std::move(frames);
  if (pictures.empty()) {
    camera_image_free(shown_.texture);
    shown_ = {};
    return;
  }
  if (look == shown_.look) {
    return;
  }
  /* (All of one view, so of one size.) */
  const Picture &first = s.pictures[order.front()->key];
  camera_image_stack(pictures, first.width, first.height, shown_.texture);
  shown_.width = first.width;
  shown_.height = first.height;
  shown_.to_document = first.to_document;
  shown_.look = look;
  shown_.layers = layers_;
}

void OnionPictures::update(const Document &doc, const std::vector<uint64_t> &layers,
                           const std::vector<OnionGhost> &ghosts, uint64_t stamp, const View &view, double budget_ms,
                           bool hurry, bool moving)
{
  if (layers.empty() || ghosts.empty() || view.width <= 0 || view.height <= 0) {
    clear();
    return;
  }
  const bool same = stamp == stamp_ && layers == layers_ && view == view_;
  std::vector<Ghost> next;
  for (const OnionGhost &g : ghosts) {
    Ghost ghost;
    ghost.at = g;
    for (const Ghost &was : ghosts_) {
      if (was.at.frame == g.frame) {
        ghost.key = was.key;
        ghost.made = was.made && same && (was.key == 0 || shared().pictures.contains(was.key));
      }
    }
    next.push_back(ghost);
  }
  if (moving && shown_.texture != 0 && stamp == stamp_ && layers == layers_ && next.size() == ghosts_.size() &&
      std::equal(next.begin(), next.end(), ghosts_.begin(),
                 [](const Ghost &a, const Ghost &b) { return a.at.frame == b.at.frame && a.at.after == b.at.after; }))
  {
    /* The last picture, moved, until the view rests (its view kept as it was, so it is made anew then). */
    return;
  }
  ghosts_ = std::move(next);
  if (stamp != stamp_ || layers != layers_) {
    copy_.reset();
  }
  stamp_ = stamp;
  layers_ = layers;
  view_ = view;

  Shared &s = shared();
  const auto began = std::chrono::steady_clock::now();
  const auto spent = [&began] {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
  };
  int made = 0;
  for (Ghost &g : ghosts_) {
    if (g.made) {
      continue;
    }
    if (spent() + s.last_ms > budget_ms && (hurry || made > 0)) {
      break;
    }
    if (!copy_) {
      copy_ = std::make_unique<Document>(doc);
    }
    const double at = spent();
    g.made = make(g);
    s.last_ms = spent() - at;
    made++;
  }
  std::vector<int> frames;
  for (const Ghost &g : ghosts_) {
    frames.push_back(g.at.frame);
  }
  const bool waiting = pending();
  if (!waiting) {
    copy_.reset();
  }
  std::vector<int> showing = shown_frames_;
  std::sort(frames.begin(), frames.end());
  std::sort(showing.begin(), showing.end());
  if (!waiting || frames != showing || layers_ != shown_.layers) {
    lay(doc);
  }
  trim();
}

void OnionPictures::trim()
{
  Shared &s = shared();
  std::set<uint64_t> held;
  for (const OnionPictures *view : s.views) {
    for (const Ghost &g : view->ghosts_) {
      held.insert(g.key);
    }
  }
  size_t bytes = 0;
  for (const auto &[key, p] : s.pictures) {
    bytes += camera_image_view_bytes(p.width, p.height);
  }
  while (bytes > PICTURES_BYTES) {
    auto oldest = s.pictures.end();
    for (auto it = s.pictures.begin(); it != s.pictures.end(); ++it) {
      if (!held.contains(it->first) && (oldest == s.pictures.end() || it->second.used < oldest->second.used)) {
        oldest = it;
      }
    }
    if (oldest == s.pictures.end()) {
      break;
    }
    bytes -= camera_image_view_bytes(oldest->second.width, oldest->second.height);
    camera_image_free(oldest->second.texture);
    s.pictures.erase(oldest);
  }
}

}  // namespace oanim
