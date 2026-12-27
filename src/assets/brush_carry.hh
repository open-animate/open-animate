#pragma once

/* The tips and papers a file carries: every picture its lines, materials and presets draw with is saved in it, so it
 * looks the same on a computer whose asset library doesn't have them (or has other pictures under those names).
 *
 * In the .oanim: brush_pictures.json lists them (tip or paper, name, whose they are), the PNGs beside it as
 * brush_pictures/<n>.png, one used twice stored once. Opened, they are kept for the session (brush_carried,
 * grain_carried in assets/brushes.hh), never put in the library. */

#include <memory>
#include <string>
#include <vector>

namespace oanim {

struct Document;

struct CarriedPictures {
  bool paper = false;
  std::string name;
  /* Whose, and what others may do with it ("" for the person's own and the app's; assets/brush_pack.hh). */
  std::string author;
  std::string licence;
  std::vector<std::shared_ptr<const std::string>> pictures;
};

/* What `doc`'s brushes draw with, each once, as its bytes are now. One that can't be found is left out. */
std::vector<CarriedPictures> brush_pictures_used(Document &doc);
/* Whether it is for the person's own use, not to pass on. */
bool brush_pictures_personal(const CarriedPictures &c);
/* Keeps what a file being opened carried. A name the library (or a file opened before) has with other pictures isn't
 * this one's: it gets a name of its own ("Chalk.001") and `doc`'s brushes that name. */
void brush_pictures_take(Document &doc, const std::vector<CarriedPictures> &carried);
/* Whose a carried tip is, for a preset made from a line drawn with it. False: not carried, or nobody's. */
bool brush_carried_credit(const std::string &tip, std::string *r_author, std::string *r_licence);

}  // namespace oanim
