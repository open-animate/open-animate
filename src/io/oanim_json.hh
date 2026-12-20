#pragma once

/* Parts of a document as the .oanim file writes and reads them (io/oanim_file.cc), each on its own: what the iPad's
 * page (src/web) and the PC send each other, a drawing, a style or a curve, written as the file writes it, so it reads
 * back the same to the bit. */

#include <nlohmann/json.hpp>

#include <map>
#include <string>

#include "anim/timing_curve.hh"
#include "data/layer.hh"
#include "data/vector.hh"

namespace oanim {

nlohmann::ordered_json vector_drawing_to_json(const VectorDrawing &drawing);
/* Read as a drawing of a file of this version is. */
VectorDrawing vector_drawing_from_json(const nlohmann::ordered_json &j);
nlohmann::ordered_json style_to_json_value(const Style &style);
Style style_from_json_value(const nlohmann::ordered_json &j);
nlohmann::ordered_json timing_curve_to_json(const TimingCurve &curve);
TimingCurve timing_curve_from_json_value(const nlohmann::ordered_json &j);
/* oanim_layer_from_json from the layer's JSON already parsed (a view's layers come inside one message). */
bool oanim_layer_from_json_value(const nlohmann::ordered_json &j, Layer &r_layer,
                                 const std::map<std::string, std::string> *raster_entries = nullptr);

}  // namespace oanim
