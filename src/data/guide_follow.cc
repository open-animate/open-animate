#include "data/guide_follow.hh"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "data/annotations.hh"
#include "data/document.hh"

namespace oanim {

std::vector<DrawingGuide> guides_followed(const Document &doc)
{
  std::vector<DrawingGuide> out;
  if (doc.guide_settings.show && doc.overlays.show && doc.overlays.guides) {
    std::copy_if(doc.guides.begin(), doc.guides.end(), std::back_inserter(out),
                 [](const DrawingGuide &g) { return !g.hidden; });
  }
  return out;
}

void GuideFollow::begin(const Document &doc, const Transform2D &to_document, float pixel)
{
  begin(guides_followed(doc), to_document, pixel);
}

void GuideFollow::begin(const std::vector<DrawingGuide> &guides, const Transform2D &to_document, float pixel)
{
  *this = GuideFollow();
  pixel_ = pixel;
  to_document_ = to_document;
  to_layer_ = to_document.inverted();
  const auto along = [&](float2 v) {
    if (length(v) > 1e-9f) {
      ways_.push_back({normalize(v), false});
    }
  };
  for (const DrawingGuide &guide : guides) {
    const std::vector<float2> &p = guide.points;
    if (p.empty()) {
      continue;
    }
    switch (guide.type) {
      case GuideType::Line:
        if (p.size() >= 2 && length(p[1] - p[0]) > 1e-9f) {
          along(p[1] - p[0]);
          lines_.push_back({p[0], normalize(p[1] - p[0])});
        }
        break;
      case GuideType::Grid:
        if (p.size() >= 2) {
          const float2 u = p[1] - p[0];
          along(u);
          along({-u.y, u.x});
        }
        break;
      case GuideType::Perspective: {
        for (const float2 &vanishing : p) {
          ways_.push_back({vanishing, true});
        }
        /* With three, every edge goes to one of them. */
        const float2 horizon = p.size() >= 2 && length(p[1] - p[0]) > 1e-9f ? p[1] - p[0] : float2(1.0f, 0.0f);
        if (p.size() <= 2) {
          along({-horizon.y, horizon.x});
        }
        if (p.size() == 1) {
          along(horizon);
        }
        break;
      }
    }
  }
  on_ = !ways_.empty();
}

float2 GuideFollow::on_guide(float2 p) const
{
  if (!on_ || !begun_) {
    return p;
  }
  if (!picked_) {
    return to_layer_.apply(start_);
  }
  return to_layer_.apply(start_ + way_ * dot(to_document_.apply(p) - start_, way_));
}

std::vector<InkSample> GuideFollow::take(const InkSample &sample)
{
  if (!on_) {
    return {sample};
  }
  const float2 at = to_document_.apply(sample.pos);
  InkSample put = sample;
  if (!begun_) {
    begun_ = true;
    start_ = at;
    float nearest = GUIDE_FOLLOW_REACH * pixel_;
    for (const auto &[p, way] : lines_) {
      const float2 on = p + way * dot(at - p, way);
      if (distance(on, at) <= nearest) {
        nearest = distance(on, at);
        start_ = on;
        way_ = way;
        picked_ = true;
      }
    }
    put.pos = to_layer_.apply(start_);
    return {put};
  }
  if (!picked_) {
    waiting_.push_back(sample);
    const float2 went = at - start_;
    if (length(went) < GUIDE_FOLLOW_PICK * pixel_) {
      return {};
    }
    float best = -1.0f;
    for (const Way &w : ways_) {
      const float2 v = w.toward ? w.at - start_ : w.at;
      if (length(v) <= 1e-9f) {
        continue;
      }
      const float2 way = normalize(v);
      const float score = std::abs(dot(went, way));
      if (score > best) {
        best = score;
        way_ = way;
      }
    }
    picked_ = true;
    std::vector<InkSample> out = std::exchange(waiting_, {});
    for (InkSample &s : out) {
      s.pos = on_guide(s.pos);
    }
    return out;
  }
  put.pos = on_guide(sample.pos);
  return {put};
}

void GuideFollow::restart()
{
  begun_ = picked_ = false;
  waiting_.clear();
}

bool GuideFollow::way(float2 &r_at, float2 &r_way) const
{
  r_at = start_;
  r_way = way_;
  return on_ && picked_;
}

std::vector<InkSample> GuideFollow::finish()
{
  return std::exchange(waiting_, {});
}

}  // namespace oanim
