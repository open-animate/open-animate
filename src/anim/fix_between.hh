#pragma once

/* What a Replace fix being edited shows besides its keys (Channel::fix_between), for code that puts keys to keep a pose as it is. */

#include <memory>
#include "data/document.hh"

namespace oanim {

class FixMains;

/* What the Replace fix being edited, if one is, has a channel show on a frame besides its keys and what the actions add there: a key
 * put there to keep what shows holds that too. */
class FixBetween {
 public:
  explicit FixBetween(const Document &doc);
  float at(const Channel<float> &ch, int frame) const;
  float2 at(const Channel<float2> &ch, int frame) const;

 private:
  std::shared_ptr<FixMains> mains_;
};

}  // namespace oanim
