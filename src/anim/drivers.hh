#pragma once

/* Working drivers out (data/driver.hh): every frame, after keys and action bone actions and before the
 * bones bend the drawings, in the order they depend on each other (a driver reading a driven value
 * goes after its driver). Each sets its number and the channel's recorded value alike, so recording
 * never takes a driven value for an edit. A driver that can't be worked out (a missing layer, a bad
 * expression, a loop) keeps its error and leaves its number alone. */

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/math.hh"
#include "data/driver.hh"
#include "data/vector.hh"

namespace oanim {

struct CopiedLayers;
struct Document;
struct Layer;

/* Works out every driver at the document's current frame. True when one posed a bone (action bone
 * actions then follow it; see animation_evaluate). On the setup frame (0) drivers leave bones and
 * shapes at rest, as constraints do. */
bool drivers_evaluate(Document &doc);

/* How many numbers `path` of `layer` holds (1 a number, 2 a position or scale, 4 a colour), 0 when
 * there is no such thing to drive. */
int driver_ref_size(Document &doc, uint64_t layer, const std::string &path);
/* The number a reference names, or false when it names nothing. */
bool driver_ref_read(Document &doc, const DriverRef &ref, float *r_value);
/* What a reference is called: "Layer 1: Angle", "Head: Opacity X", "Box 1: Fill Color R". */
std::string driver_ref_label(Document &doc, const DriverRef &ref);

/* The driver of a number, or null. */
Driver *driver_find(Document &doc, const DriverRef &target);
/* The references a field shows: one per component (`component` -1 on a two-number channel or a
 * colour is all of them). Empty when it can't be driven (points and curves, a component past its
 * end). */
std::vector<DriverRef> driver_field_refs(Document &doc, uint64_t layer, const std::string &path, int component);
/* A shape's colour as a driver path: "shapes[<id>].fill" or ".line". */
std::string driver_shape_color_path(uint64_t shape_id, bool fill);
/* A shape's row of X and Y in the Shape tab as a driver path: "shapes[<id>].position". It is what the
 * row shows: on frame 0 the middle of its points (Position), on other frames how far that has moved
 * from the setup pose (Transform, what their keys hold). Driving it moves the points together,
 * keeping their own motion. */
std::string driver_shape_position_path(uint64_t shape_id);

/* A shape of `layers` (a layer and its live copies) became part of another: what read it reads that one, and a driver of its
 * fill or line drives that one's where the look is the one it had and nothing drives it. */
void drivers_shape_joined(Document &doc, const std::set<uint64_t> &layers, const ShapesJoined::Join &join);

/* Part of a shape of `layers` became a shape of its own: what drove the whole one drives both. Whether anything did. */
bool drivers_shape_split(Document &doc, const std::set<uint64_t> &layers, const ShapesJoined::Join &split);

/* Layers copied (old id to new): the drivers of the old ones copied onto the new ones, their
 * variables reading the copies where they read a copied layer. */
void drivers_copy_for_layers(Document &doc, const std::map<uint64_t, uint64_t> &remap,
                             const std::map<uint64_t, uint64_t> *shapes = nullptr);

/* Two-way links (data/driver.hh, Driver::two_way). The factor a driver's expression scales its one
 * variable by (var 1, -var -1, var * 0.5, 2 * var, var / 4), or false with why it can't be 2-Way Linked. */
bool driver_two_way_factor(const Driver &d, float *r_factor, std::string *r_why);
/* Makes `d` 2-Way Linked: its factor from its expression (a Flip for a minus) and each side's rest; its keys then go
 * together by driver_two_way_keys_join. False with why when it can't be: not one variable times a
 * number, a side that is linked already in another way, a loop through an action bone action. */
bool driver_two_way_link(Document &doc, Driver &d, std::string *r_why);
/* The keys of the properties just linked, `linked`, stored once: the variables', or with `keep_target` the driven
 * properties' turned into the variables'. Returns how many keys went. */
int driver_two_way_keys_join(Document &doc, const std::vector<DriverRef> &linked, bool keep_target);
/* Every driver's paths brought up to date with what they name (a bone renamed, an item moved), drivers whose target is gone
 * taken out: before an undo step holds them. */
void drivers_follow(Document &doc);
/* What each driver's paths name now is what they follow from here on: for a document put back from an undo step, whose
 * layers and drivers can be from different times. */
void drivers_follow_afresh(Document &doc);
/* A field's rest: a bone's pose part at rest (no change from the setup pose, a scale of 1), else its value
 * on frame 0 (its key there, or its value now). */
float driver_field_rest(Document &doc, const DriverRef &ref);
/* How many keys linking would drop: the driven property's (or with `keep_target` the variable's). */
int driver_two_way_drop_count(Document &doc, const Driver &d, bool keep_target);
/* Before a 2-Way Linked driver is taken off (Unlink): the driven property gets keys of its own that move it
 * as the link did, so nothing changes on screen. */
void driver_two_way_bake(Document &doc, const Driver &d);
/* After a driver on `target` is taken off: a bone's pose it gave off frame 0, with no keys of its own, isn't the bone's
 * rest, so it is an edit of this frame (keyed as one is), or with Auto Keying off goes back to the rest. */
void driver_target_let_go(Document &doc, const DriverRef &target);
/* Where a 2-Way Linked property's keys are kept: the property it is linked with, `layer` and `path` changed to it. False,
 * changing nothing, for any that isn't driven by a link (both numbers of a two-number one, by the same property). */
bool driver_two_way_keys_home(Document &doc, uint64_t &layer, std::string &path);
/* layer_key_state (anim/animation.hh) for the fields of `layer`, a linked one's by the keys it plays. */
int fields_key_state(Document &doc, Layer &layer, const std::vector<std::string> &paths);
/* An operator that keys the driven side of a link: the keys go to the property it is linked with, where the link's are
 * kept, holding what shows there. Made before it runs, with finish() after. */
class TwoWayKeys {
 public:
  explicit TwoWayKeys(const Document &doc);
  void finish(Document &doc) const;

 private:
  std::vector<DriverRef> unkeyed_;
  /* One number of a two-number channel linked alone: the other's keys are the channel's own, so what it held on the
   * frame shown, to see that frame keyed. */
  struct Half {
    DriverRef target;
    bool keyed = false;
    float2 value;
  };
  std::vector<Half> halves_;
  int frame_ = 0;
  std::string action_;
  uint64_t action_layer_ = 0;
};
struct PastedChannel;
/* Keys just pasted (still the picked ones) onto a two-number channel with one number 2-Way Linked alone: that number of
 * each goes to the property it is linked with, whose keys the link plays. What it went from and onto, for the status bar,
 * or nothing. */
std::string driver_two_way_pasted(Document &doc, const std::vector<PastedChannel> &pasted);
/* I put keys on `layer` on the frame shown (on `paths`, or all of it): where one number of a two-number channel keyed is linked
 * alone and the side read has no keys yet, that side starts to be keyed there too, as the link plays its keys and not that
 * number's own. Returns what was, by name ("" nothing). */
std::string driver_two_way_halves_start(Document &doc, uint64_t layer, const std::vector<std::string> *paths = nullptr);
/* What a field is in a two-way link: 0 none, 1 the driven side, 2 the side read (the keys' owner). */
int driver_two_way_role(Document &doc, const DriverRef &ref);

/* A driver that copies `source` (Copy As New Driver): its variable reads it, the expression is "var". */
Driver driver_copying(const DriverRef &source);

/* The drivers copied (Copy As New Driver, Copy Driver): one per number of the field copied, for
 * Paste Driver. The app's own, not the system's. */
std::vector<Driver> &driver_clipboard();
/* The layers there were where they were copied. */
CopiedLayers &driver_clipboard_layers();

}  // namespace oanim
