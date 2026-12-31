#pragma once

/* Edit Frame 0 (Document::edit_frame_zero): artwork made or changed on another frame, as it shows there, stored in frame
 * 0's artwork so that this frame shows it where it was put. */

#include <map>
#include <memory>
#include <vector>

#include "data/vector.hh"

namespace oanim {

struct Document;
struct Layer;

/* From a layer's place in the scene (`from`) into the space `into` goes to: nothing at all for two that lie the same. The last
 * digits of one place undone by the other would send what is on a fold of a bend to its other side. */
Transform2D place_to_place(const Transform2D &into, const Transform2D &from);

/* Artwork just put into a layer's drawing (its points from `point` on, its curves from `curve` on), made of artwork that was
 * stored as `stored`, point for point, in this layer's space: where that shows the same here, it is stored just so again.
 * What fitted its lines to the bend it was in, which their handles have in them now, is in CurvePoint::wire_fit_in there. */
struct ArtworkMade {
  size_t point = 0, curve = 0;
  VectorDrawing stored;
};

/* While one is on, `doc` is on frame 0 with its drawings, points and handles, as they show on the frame it was on, and its
 * layers where they are there: what changes frame 0's artwork can work on it as it is. finish() takes what it made to
 * where it rests. */
class FrameZeroEdit {
 public:
  FrameZeroEdit() = default;
  ~FrameZeroEdit();
  FrameZeroEdit(const FrameZeroEdit &) = delete;
  FrameZeroEdit &operator=(const FrameZeroEdit &) = delete;

  /* Nothing unless `doc` is in Edit Frame 0. */
  void begin(Document &doc);
  bool on() const
  {
    return doc_ != nullptr;
  }
  /* Back to the frame it was on. What wasn't touched rests where it did; new or moved points and handles where they now
   * show as they were put. False, and `doc` as it was, where a deform shows no place at rest there (it says so). */
  bool finish();
  /* Back as it was. */
  void cancel();
  /* What `made` says of what was put into `layer`, its lines as they are to be drawn there. */
  void made_from(uint64_t layer, std::vector<ArtworkMade> made);

 private:
  Document *doc_ = nullptr;
  /* The document before. */
  std::unique_ptr<Document> before_;
  /* The drawings as they were given, by layer. */
  std::map<uint64_t, VectorDrawing> given_;
  std::map<uint64_t, std::vector<ArtworkMade>> made_;
};

/* What cuts or paints on drawings a FrameZeroEdit gave does it within one. What such an edit puts in turns as what is there
 * does, by how far that is from its place at rest: but there every place given is at rest, as the frame it is given for shows
 * it. In here the drawings have their own rest, and that frame's change from it. A layer bent there is as it shows,
 * what its keys change turned and sized as the bend does, and taken back where what is put in lies. Nothing without a
 * FrameZeroEdit. The layers stay where they are meanwhile. `into`: the one of them that is given something new keyed as the
 * others are, though it may have no keys itself, or nothing at all. */
class RestKnown {
 public:
  RestKnown(const Document &doc, const std::vector<Layer *> &layers, const Layer *into = nullptr);
  ~RestKnown();
  RestKnown(const RestKnown &) = delete;
  RestKnown &operator=(const RestKnown &) = delete;

 private:
  int frame_ = 0;
  const Document *there_ = nullptr;
  struct Known {
    VectorDrawing *drawing = nullptr;
    /* Points from this id on are put in here. */
    uint64_t next_id = 0;
    /* All there is is where its keys have it. */
    bool keyed = true;
    /* A layer bent there: as it is stored, how its changes were carried, and the drawing with them. */
    const Layer *bent = nullptr;
    /* By more than bones: all of it by the same. */
    bool deformed = false;
    Transform2D by;
    VectorDrawing carried;
  };
  bool as_keyed(const Known &known, const MeshPoint &p) const;
  bool as_keyed(const Known &known, const MeshPoint &p, const CurvePoint &cp, bool in) const;
  void keys_unbend(const Known &known) const;
  std::vector<Known> drawings_;
};

/* Whether points put into `layer`'s lines (the Knife, Subdivide) go straight into the drawing as it is stored, with no
 * FrameZeroEdit in Edit Frame 0 either: they leave a line's shape as it was, at rest and as a deform bends it. Not where
 * bones bend it, by weights or along their curves: they move its points, not the line between, which one more point there
 * changes. FrameZeroEdit keeps it where it shows. */
bool splits_as_stored(const Document &doc, const Layer &layer);

/* Whether what is moved on the frame shown is taken into frame 0's artwork (Edit Frame 0), not keyed. */
bool edits_go_into_setup(const Document &doc);

/* `layer`'s drawing with its points and handles where they show, as a FrameZeroEdit begun now gives it. */
VectorDrawing drawing_given(const Document &doc, const Layer &layer);

/* Artwork put into `layer` with no keys, its places and lines as they are to show on the frame shown: stored so that they do,
 * as near as what bends the layer lets them. */
void artwork_put_where_shown(const Document &doc, Layer &layer, const std::vector<ArtworkMade> &made);

/* `layer`'s drawing as it shows, its points and handles; what each handle still needs for the line beside it as a deform
 * draws it is in CurvePoint::wire_fit_in and wire_fit_out. */
VectorDrawing drawing_drawn(const Document &doc, const Layer &layer);
/* What fits `drawn`'s lines to their bend put into the handles of `drawing`, which has the same curves: for what is made from
 * them where nothing bends it. */
void drawing_fits_add(VectorDrawing &drawing, const VectorDrawing &drawn);

}  // namespace oanim
