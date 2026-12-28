#pragma once

/* The pose library (the Asset Shelf's Poses): poses kept in the file (Document::poses), each Copy Pose's record of the
 * bones and points selected when it was saved, under a name and a collection. Its rows are the collections the
 * selection is in (every collection with poses while nothing is selected); a click puts the pose back on the frame
 * shown. Operators poselib.*. */

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "anim/keep_poses.hh"
#include "core/math.hh"
#include "data/document.hh"

namespace oanim {

struct Context;

void pose_library_operators_register();

PoseAsset *pose_asset_find(Document &doc, uint64_t id);
const PoseAsset *pose_asset_find(const Document &doc, uint64_t id);
/* The document's collections the selected bones, the drawings whose points are selected and the picked layers (selected
 * in the Layers editor, or active) are in, in the order of the document's collections. */
std::vector<uint64_t> pose_selection_collections(Context &C);

/* The saved poses carried along with a new rest (Apply Pose as Rest Pose with Keep Animation): a pose holds changes from
 * the rest, as keys do, so each is worked out again to show what it showed. */
class PosesCarried {
 public:
  /* Before anything changes: where each pose's points of `drawings` show with it on. */
  PosesCarried(Document &doc, const std::vector<uint64_t> &drawings);
  /* After the bones rest anew, `before` how they did (setup_snapshot_hang done). */
  void bones(const SetupSnapshot &before);
  /* After everything, on the frame it began on: the points, and the poses put back in the file. Returns how many changed. */
  int finish();

 private:
  /* By drawing, then by point id: where the point shows, and by (curve, place on it) its handles. */
  struct Drawing {
    std::map<uint64_t, float2> points;
    std::map<std::pair<size_t, size_t>, std::pair<float2, float2>> handles;
  };
  void posed(size_t pose, const std::function<void(nlohmann::ordered_json &, const Layer &, const std::vector<Transform2D> &)> &f);

  Document &doc_;
  std::vector<uint64_t> drawings_;
  std::vector<nlohmann::ordered_json> poses_;
  std::vector<std::map<uint64_t, Drawing>> shown_;
  std::vector<char> changed_;
};

/* A row of the shelf's Poses: a collection (0: Unsorted, for poses whose collection is gone) and its poses, in the
 * order they were saved. */
struct PoseShelfRow {
  uint64_t collection = 0;
  std::string name;
  std::vector<uint64_t> poses;
};
/* A row for each collection the selection is tagged with (pose_selection_collections) that has poses: nothing tagged,
 * no rows. `search` looks through every collection's poses and Unsorted instead, keeping the poses whose name holds it
 * (any case), and the rows with any.
 * `pinned` (rows pinned one by one): those collections' rows first (0 Unsorted), whatever is selected (while searching,
 * those with poses that match), then the others not among them. */
std::vector<PoseShelfRow> pose_shelf_rows(Context &C, const std::string &search,
                                          const std::vector<uint64_t> &pinned = {});

/* A copy of `doc` with the pose put on (on frame 0, where poses don't go, on frame 1), for its thumbnail: nothing in
 * `doc` changes. The box (document space) its thumbnail frames: its Frame to Selected points where they show, else what
 * it moves from the setup pose (all of the character when nothing); and the layers to show (the bone layer and the
 * drawings outside it). False when none of its bones and points is in the file. */
bool pose_posed_copy(const Document &doc, const PoseAsset &pose, Document &r_copy, float2 *r_lo, float2 *r_hi,
                     std::vector<uint64_t> *r_layers);
/* The square (middle and side, document space) a thumbnail shows round pose_posed_copy's box: the box with room round. */
void pose_thumbnail_square(float2 lo, float2 hi, float2 *r_center, float *r_side);

}  // namespace oanim
