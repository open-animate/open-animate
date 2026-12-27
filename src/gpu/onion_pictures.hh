#pragma once

/* Onion skins' faded ghosts (OnionStyle::Faded): the edited drawings as they render on the ghosts' frames, each a
 * picture of its own tinted and faded as one (so what overlaps inside it doesn't show through), laid over each other,
 * the furthest undermost, into one picture for the canvas to draw under what is edited (SceneRenderer::set_ghosts).
 * A ghost's picture is kept while what it is drawn from stays the same, whatever else changes. */

#include <cstdint>
#include <memory>
#include <vector>

#include "anim/onion.hh"
#include "core/math.hh"
#include "gpu/scene_renderer.hh"

namespace oanim {

/* How long a frame may take over making faded onion skins, past the one it always makes (ms). */
inline constexpr double ONION_BUDGET_MS = 8.0;

/* One view's ghosts. The pictures and the renderer making them are shared by every view. */
class OnionPictures {
 public:
  /* How the canvas is drawn: its size and place, and the settings its look depends on. */
  struct View {
    int width = 0, height = 0;
    Transform2D document_to_image;
    int quality = 1, samples = 1;
    bool solid = false, solid_line_art = true, overscan = false;
    bool operator==(const View &o) const;
  };

  OnionPictures();
  ~OnionPictures();

  /* The ghosts of `layers` at `ghosts`, for `view`. `stamp` is another whenever the document may have changed. At
   * least one missing ghost is made a call, more while `budget_ms` lasts; none past the budget with `hurry` (the frame
   * is changing) and none while the view is `moving`, when the last picture stands, moved. Ghosts whose frames stay the
   * same while they are made again show as they were until all of them are. */
  void update(const Document &doc, const std::vector<uint64_t> &layers, const std::vector<OnionGhost> &ghosts,
              uint64_t stamp, const View &view, double budget_ms, bool hurry, bool moving);
  void clear();
  /* What to give the canvas's renderer. */
  const SceneRenderer::Ghosts &shown() const { return shown_; }
  /* Some of the ghosts are still to be made. */
  bool pending() const;
  /* Where the ghosts are drawn, in the document (false: no ghosts, or not known). */
  bool bounds(float2 *r_lo, float2 *r_hi) const;

 private:
  struct Ghost {
    OnionGhost at;
    /* Its picture (0: it has none yet), and whether that is made for this stamp and view, all of it. */
    uint64_t key = 0;
    bool made = false;
  };
  bool make(Ghost &ghost);
  /* Lets go of the pictures used longest ago past what is kept, never those a view shows. */
  static void trim();
  void lay(const Document &doc);

  std::vector<Ghost> ghosts_;
  std::vector<uint64_t> layers_;
  uint64_t stamp_ = 0;
  View view_;
  /* The document as it was when the ghosts were asked for, gone to their frames; let go of once they are made. */
  std::unique_ptr<Document> copy_;
  /* The frames the picture shown has, for telling the same ghosts made again from others. */
  std::vector<int> shown_frames_;
  SceneRenderer::Ghosts shown_;
};

/* Ghosts' pictures drawn so far (not taken from those kept): for tests and measuring. */
int onion_pictures_drawn();
/* The renderer and the pictures let go of, while their OpenGL context is still there (the app closing). */
void onion_pictures_free();

}  // namespace oanim
