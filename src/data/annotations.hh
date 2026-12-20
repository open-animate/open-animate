/* Annotations and drawing guides: notes and visual aids over the drawing, never part of it. They aren't
 * layers, are never rendered, aren't masked or moved by bones, look the same on every frame, and the
 * drawing tools take no notice of them. Both are in document space and saved with the document (and
 * undone with it); the viewport draws them as overlays (Overlays > Annotations, Overlays > Guides). */

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/math.hh"

namespace oanim {

struct Document;

/* What an annotation line's end looks like: its arrow style. */
enum class AnnotationEnd : uint8_t { None, Arrow, OpenArrow, Segment, Dot };
inline constexpr int ANNOTATION_END_COUNT = 5;
const char *annotation_end_identifier(AnnotationEnd end);
const char *annotation_end_name(AnnotationEnd end);
bool annotation_end_from_identifier(const std::string &identifier, AnnotationEnd *r_end);

inline constexpr Color ANNOTATION_COLOR = {0.93f, 0.25f, 0.2f, 1.0f};

/* One note: a polyline in document space, with what its two ends look like, in the colour and thickness (screen
 * pixels, so a note reads the same at any zoom) it was drawn in. Notes are one set, with no layers;
 * older files' annotation layers are merged, each note keeping its layer's look. */
struct AnnotationStroke {
  std::vector<float2> points;
  AnnotationEnd start = AnnotationEnd::None;
  AnnotationEnd end = AnnotationEnd::None;
  Color color = ANNOTATION_COLOR;
  float thickness = 3.0f;
  bool operator==(const AnnotationStroke &) const = default;
};

inline constexpr float ANNOTATION_THICKNESS_MIN = 1.0f;
inline constexpr float ANNOTATION_THICKNESS_MAX = 20.0f;

/* Drawing guides (only to look at): Line, a measure between its two handles, with a tick across each end; and Perspective, one to three vanishing points with a fan of
 * `lines` lines round each and the horizon through the first two (level through a lone one), and Grid,
 * square cells from the origin handle, the second handle at a cell's corner along one side (its size
 * and turn). */
enum class GuideType : uint8_t { Line, Perspective, Grid };
const char *guide_type_identifier(GuideType type);
const char *guide_type_name(GuideType type);
bool guide_type_from_identifier(const std::string &identifier, GuideType *r_type);

struct DrawingGuide {
  GuideType type = GuideType::Line;
  /* Its handles, in document space: Line 2, Perspective 1 to 3 (the vanishing points), Grid 2. */
  std::vector<float2> points;
  /* Perspective: how many lines go round each vanishing point. */
  int lines = 24;
  bool hidden = false;
  bool locked = false;
  bool operator==(const DrawingGuide &) const = default;
};

inline constexpr int GUIDE_LINES_MIN = 4;
inline constexpr int GUIDE_LINES_MAX = 180;

/* How all the document's guides show: one colour, a hue at full strength. */
struct GuideSettings {
  bool show = true;
  /* Degrees, 0 to 360. */
  int hue = 0;
  /* Percent. */
  int opacity = 100;
  bool operator==(const GuideSettings &) const = default;
};

/* A Line guide shorter than this is gone when the drag ends. */
inline constexpr float GUIDE_LINE_MIN_LENGTH = 0.001f;

/* What a drag does to a Line guide: Draw places the second end of a new one, End moves one end, RotateEnd
 * turns one end round the other and RotateCenter both round the middle (both keep its length), Move
 * carries it along. */
enum class GuideGrab : uint8_t { None, Draw, End, RotateEnd, RotateCenter, Move };

/* Takes out every note the circle of `radius` round `center` (document space) touches, whole: its line, as wide as
 * it is drawn (`pixel`: document units a screen pixel stands for). Returns whether any went. */
bool annotation_erase(Document &doc, float2 center, float radius, float pixel);

/* The handles a guide of `type` has (Perspective: `count` of them, 1 to 3). */
int guide_point_count(GuideType type, int count = 2);
/* A guide made sensible: its handles counted for its type (missing ones put beside the others),
 * Lines in range, a Grid cell not too small. */
void guide_validate(DrawingGuide &guide);
/* The guide's lines as segments covering the box `lo`..`hi` (document space), for drawing and picking.
 * A grid whose cells are under `min_cell` across draws none (too dense to see). */
void guide_segments(const DrawingGuide &guide, float2 lo, float2 hi, float min_cell,
                    std::vector<std::pair<float2, float2>> &r_segments);
/* How far `p` is from the guide's nearest line within the box (for picking it). */
float guide_distance(const DrawingGuide &guide, float2 p, float2 lo, float2 hi, float min_cell);
/* A Line guide's two handles after a drag from `press` to `mouse` (document space), `start` being where
 * they were; `end` is the end that goes (Draw, End, RotateEnd). `constrain` is Ctrl's snap: Draw keeps to
 * 45 degree steps; End and the turns also take the line's old angle or its opposite when nearer; Move
 * keeps to the axes. */
std::vector<float2> guide_line_drag(GuideGrab grab, int end, const std::vector<float2> &start, float2 press,
                                    float2 mouse, bool constrain);

}  // namespace oanim
