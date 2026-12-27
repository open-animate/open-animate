#include "data/raster.hh"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <random>
#include <unordered_map>

#include <miniz.h>

#include "core/parallel.hh"
#include "data/camera.hh"
#include "data/document.hh"

namespace oanim {

static constexpr int TILE_PIXELS = RASTER_TILE * RASTER_TILE;

uint16_t raster_half(float f)
{
  uint32_t x;
  std::memcpy(&x, &f, 4);
  const uint32_t sign = (x >> 16) & 0x8000u;
  x &= 0x7fffffffu;
  if (x >= 0x7f800000u) {
    /* inf and nan: paint is never either; kept finite. */
    return uint16_t(sign | 0x7bffu);
  }
  if (x >= 0x477fe000u) {
    return uint16_t(sign | 0x7bffu);
  }
  if (x < 0x38800000u) {
    /* Subnormal or zero: rounded to the nearest. */
    if (x < 0x33000000u) {
      return uint16_t(sign);
    }
    const uint32_t e = x >> 23;
    const uint32_t m = (x & 0x7fffffu) | 0x800000u;
    /* The value is m * 2^(e - 150), a half's subnormal step 2^-24. */
    const uint32_t shift = 126u - e;
    uint32_t h = m >> shift;
    const uint32_t rest = m & ((1u << shift) - 1u), half = 1u << (shift - 1u);
    if (rest > half || (rest == half && (h & 1u))) {
      h++;
    }
    return uint16_t(sign | h);
  }
  /* Normal: round to nearest even. */
  uint32_t h = ((x - 0x38000000u) >> 13);
  const uint32_t rest = x & 0x1fffu;
  if (rest > 0x1000u || (rest == 0x1000u && (h & 1u))) {
    h++;
  }
  return uint16_t(sign | h);
}

float raster_float(uint16_t h)
{
  static const std::vector<float> table = [] {
    std::vector<float> t(65536);
    for (uint32_t i = 0; i < 65536; i++) {
      const uint32_t sign = (i & 0x8000u) << 16, e = (i >> 10) & 0x1fu, m = i & 0x3ffu;
      float f;
      if (e == 0) {
        f = std::ldexp(float(m), -24);
      }
      else if (e == 31) {
        f = m ? NAN : INFINITY;
      }
      else {
        f = std::ldexp(float(m | 0x400u), int(e) - 25);
      }
      uint32_t bits;
      std::memcpy(&bits, &f, 4);
      bits |= sign;
      std::memcpy(&f, &bits, 4);
      t[i] = f;
    }
    return t;
  }();
  return table[h];
}

static std::atomic<uint64_t> g_tile_serial{1};

/* Every tile made, while something holds it. */
static std::mutex g_live_lock;
static std::unordered_map<uint64_t, std::weak_ptr<const RasterTile>> g_live;
static size_t g_live_tidy_at = 1024;

static void tile_register(const std::shared_ptr<RasterTile> &tile)
{
  std::lock_guard<std::mutex> lock(g_live_lock);
  g_live[tile->serial] = tile;
  if (g_live.size() >= g_live_tidy_at) {
    std::erase_if(g_live, [](const auto &item) { return item.second.expired(); });
    g_live_tidy_at = std::max<size_t>(1024, g_live.size() * 2);
  }
}

RasterTilePtr raster_tile_by_serial(uint64_t serial)
{
  std::lock_guard<std::mutex> lock(g_live_lock);
  const auto it = g_live.find(serial);
  return it != g_live.end() ? it->second.lock() : nullptr;
}

void raster_tiles_hold(std::vector<RasterTilePtr> tiles)
{
  static std::vector<RasterTilePtr> held;
  std::lock_guard<std::mutex> lock(g_live_lock);
  held.swap(tiles);
}

uint64_t raster_session()
{
  static const uint64_t session = [] {
    std::random_device device;
    return (uint64_t(device()) << 32) ^ uint64_t(device()) ^
           uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
  }();
  return session;
}

RasterTilePtr raster_tile_make(const float *rgba)
{
  bool any = false;
  for (int i = 0; i < TILE_PIXELS && !any; i++) {
    /* A half float's least step: anything fainter would be stored as clear. */
    any = rgba[i * 4 + 3] >= 3e-8f;
  }
  if (!any) {
    return nullptr;
  }
  auto tile = std::make_shared<RasterTile>();
  tile->rgba.resize(size_t(TILE_PIXELS) * 4);
  for (size_t i = 0; i < tile->rgba.size(); i++) {
    tile->rgba[i] = raster_half(rgba[i]);
  }
  tile->serial = g_tile_serial.fetch_add(1);
  tile_register(tile);
  return tile;
}

RasterTilePtr raster_tile_from_halves(std::vector<uint16_t> &&rgba)
{
  bool any = false;
  for (size_t i = 3; i < rgba.size() && !any; i += 4) {
    any = (rgba[i] & 0x7fffu) != 0;
  }
  if (!any || rgba.size() != size_t(TILE_PIXELS) * 4) {
    return nullptr;
  }
  auto tile = std::make_shared<RasterTile>();
  tile->rgba = std::move(rgba);
  tile->serial = g_tile_serial.fetch_add(1);
  tile_register(tile);
  return tile;
}

void raster_tile_floats(const RasterTile &tile, float *r_rgba)
{
  for (size_t i = 0; i < tile.rgba.size(); i++) {
    r_rgba[i] = raster_float(tile.rgba[i]);
  }
}

bool raster_painted_bounds(const RasterImage &image, float2 &r_lo, float2 &r_hi)
{
  int box[4] = {INT_MAX, INT_MAX, INT_MIN, INT_MIN};
  for (const auto &[key, tile] : image.tiles) {
    std::call_once(tile->painted_once, [&] {
      int *p = tile->painted;
      p[0] = p[1] = RASTER_TILE;
      p[2] = p[3] = 0;
      for (int y = 0; y < RASTER_TILE; y++) {
        for (int x = 0; x < RASTER_TILE; x++) {
          if ((tile->rgba[size_t(y * RASTER_TILE + x) * 4 + 3] & 0x7fffu) != 0) {
            p[0] = std::min(p[0], x);
            p[1] = std::min(p[1], y);
            p[2] = std::max(p[2], x + 1);
            p[3] = std::max(p[3], y + 1);
          }
        }
      }
    });
    if (tile->painted[0] >= tile->painted[2]) {
      continue;
    }
    const int x = raster_tile_x(key) * RASTER_TILE, y = raster_tile_y(key) * RASTER_TILE;
    box[0] = std::min(box[0], x + tile->painted[0]);
    box[1] = std::min(box[1], y + tile->painted[1]);
    box[2] = std::max(box[2], x + tile->painted[2]);
    box[3] = std::max(box[3], y + tile->painted[3]);
  }
  if (box[0] >= box[2]) {
    return false;
  }
  r_lo = {float(box[0]) * image.pixel_size, float(box[1]) * image.pixel_size};
  r_hi = {float(box[2]) * image.pixel_size, float(box[3]) * image.pixel_size};
  return true;
}

Color raster_pixel(const RasterImage &image, float2 p)
{
  const float ps = std::max(image.pixel_size, 1e-9f);
  const double fx = std::floor(double(p.x) / ps), fy = std::floor(double(p.y) / ps);
  if (std::abs(fx) > 1e9 || std::abs(fy) > 1e9) {
    return {0, 0, 0, 0};
  }
  const int64_t ix = int64_t(fx), iy = int64_t(fy);
  const int tx = int(std::floor(double(ix) / RASTER_TILE)), ty = int(std::floor(double(iy) / RASTER_TILE));
  const auto it = image.tiles.find(raster_tile_key(tx, ty));
  if (it == image.tiles.end() || !it->second) {
    return {0, 0, 0, 0};
  }
  const int x = int(ix - int64_t(tx) * RASTER_TILE), y = int(iy - int64_t(ty) * RASTER_TILE);
  const uint16_t *px = &it->second->rgba[(size_t(y) * RASTER_TILE + size_t(x)) * 4];
  return {raster_float(px[0]), raster_float(px[1]), raster_float(px[2]), raster_float(px[3])};
}

size_t raster_bytes(const RasterImage &image)
{
  return image.tiles.size() * size_t(TILE_PIXELS) * 4 * sizeof(uint16_t);
}

float raster_resolution(const Document &doc, const RasterImage &image)
{
  return 2.0f / float(std::max(doc.height, 1)) / std::max(image.pixel_size, 1e-9f) * 100.0f;
}

float raster_pixel_size_for(const Document &doc, float percent)
{
  percent = std::clamp(std::isfinite(percent) ? percent : 100.0f, RASTER_RESOLUTION_MIN, RASTER_RESOLUTION_MAX);
  return 2.0f / float(std::max(doc.height, 1)) / (percent / 100.0f);
}

float raster_camera_resolution(const Document &doc, const Layer &layer)
{
  /* The closest the camera comes: an animated zoom is matched where the layer shows biggest. */
  float zoom = camera_zoom(doc);
  for (const CustomChannel &c : doc.camera.custom_channels) {
    if (c.path == "zoom") {
      for (const auto &key : c.keys.keys) {
        zoom = std::max(zoom, std::exp2(key.value));
      }
    }
  }
  const float scale = layer_world_transform(doc, layer.id).scale();
  return std::clamp(zoom * scale * 100.0f, RASTER_RESOLUTION_MIN, RASTER_RESOLUTION_MAX);
}

void raster_resample(RasterImage &image, float pixel_size)
{
  pixel_size = std::max(pixel_size, 1e-9f);
  const float old_size = std::max(image.pixel_size, 1e-9f);
  if (std::abs(pixel_size - old_size) <= old_size * 1e-6f) {
    image.pixel_size = pixel_size;
    return;
  }
  const RasterImage old = image;
  image.tiles.clear();
  image.pixel_size = pixel_size;
  if (old.tiles.empty()) {
    return;
  }
  /* The new tiles the old ones reach. */
  const float ratio = pixel_size / old_size;
  std::vector<int64_t> keys;
  for (const auto &[key, tile] : old.tiles) {
    const float x0 = float(raster_tile_x(key)) * RASTER_TILE / ratio, y0 = float(raster_tile_y(key)) * RASTER_TILE / ratio;
    const float x1 = x0 + RASTER_TILE / ratio, y1 = y0 + RASTER_TILE / ratio;
    for (int ty = int(std::floor((y0 - 2.0f) / RASTER_TILE)); ty <= int(std::floor((y1 + 2.0f) / RASTER_TILE)); ty++) {
      for (int tx = int(std::floor((x0 - 2.0f) / RASTER_TILE)); tx <= int(std::floor((x1 + 2.0f) / RASTER_TILE)); tx++) {
        keys.push_back(raster_tile_key(tx, ty));
      }
    }
  }
  std::sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  /* An old pixel's colour, clear outside the tiles. */
  const auto old_at = [&](int64_t ix, int64_t iy, float out[4]) {
    const int tx = int(std::floor(double(ix) / RASTER_TILE)), ty = int(std::floor(double(iy) / RASTER_TILE));
    const auto it = old.tiles.find(raster_tile_key(tx, ty));
    if (it == old.tiles.end()) {
      out[0] = out[1] = out[2] = out[3] = 0.0f;
      return;
    }
    const int x = int(ix - int64_t(tx) * RASTER_TILE), y = int(iy - int64_t(ty) * RASTER_TILE);
    const uint16_t *px = &it->second->rgba[(size_t(y) * RASTER_TILE + size_t(x)) * 4];
    for (int c = 0; c < 4; c++) {
      out[c] = raster_float(px[c]);
    }
  };
  std::vector<RasterTilePtr> made(keys.size());
  parallel_for(keys.size(), 1, [&](size_t begin, size_t end) {
    std::vector<float> pixels(size_t(TILE_PIXELS) * 4);
    for (size_t k = begin; k < end; k++) {
      const int tx = raster_tile_x(keys[k]), ty = raster_tile_y(keys[k]);
      for (int y = 0; y < RASTER_TILE; y++) {
        for (int x = 0; x < RASTER_TILE; x++) {
          float *out = &pixels[(size_t(y) * RASTER_TILE + size_t(x)) * 4];
          /* The new pixel's middle in old pixels. */
          const double cx = (double(tx) * RASTER_TILE + x + 0.5) * ratio, cy = (double(ty) * RASTER_TILE + y + 0.5) * ratio;
          if (ratio <= 1.0f) {
            /* Growing: bilinear between the old pixels' middles. */
            const double sx = cx - 0.5, sy = cy - 0.5;
            const int64_t ix = int64_t(std::floor(sx)), iy = int64_t(std::floor(sy));
            const float fx = float(sx - double(ix)), fy = float(sy - double(iy));
            float a[4], b[4], c[4], d[4];
            old_at(ix, iy, a);
            old_at(ix + 1, iy, b);
            old_at(ix, iy + 1, c);
            old_at(ix + 1, iy + 1, d);
            for (int ch = 0; ch < 4; ch++) {
              out[ch] = (a[ch] * (1 - fx) + b[ch] * fx) * (1 - fy) + (c[ch] * (1 - fx) + d[ch] * fx) * fy;
            }
            continue;
          }
          /* Shrinking: the old pixels under the new one averaged, each by how much of it they cover. */
          const double x0 = cx - ratio * 0.5, x1 = cx + ratio * 0.5, y0 = cy - ratio * 0.5, y1 = cy + ratio * 0.5;
          float sum[4] = {0, 0, 0, 0};
          double weight = 0.0;
          for (int64_t iy = int64_t(std::floor(y0)); double(iy) < y1; iy++) {
            const double wy = std::min(y1, double(iy + 1)) - std::max(y0, double(iy));
            for (int64_t ix = int64_t(std::floor(x0)); double(ix) < x1; ix++) {
              const double w = (std::min(x1, double(ix + 1)) - std::max(x0, double(ix))) * wy;
              if (w <= 0.0) {
                continue;
              }
              float px[4];
              old_at(ix, iy, px);
              for (int ch = 0; ch < 4; ch++) {
                sum[ch] += float(w) * px[ch];
              }
              weight += w;
            }
          }
          for (int ch = 0; ch < 4; ch++) {
            out[ch] = weight > 0.0 ? sum[ch] / float(weight) : 0.0f;
          }
        }
      }
      made[k] = raster_tile_make(pixels.data());
    }
  });
  for (size_t k = 0; k < keys.size(); k++) {
    if (made[k]) {
      image.tiles[keys[k]] = std::move(made[k]);
    }
  }
}

/* Saved: a small header, then the half floats deflated. */
static constexpr uint32_t PACK_MAGIC = 0x31544152u; /* "RAT1" */

std::shared_ptr<const std::string> raster_tile_pack(const RasterTile &tile)
{
  std::lock_guard<std::mutex> lock(tile.packing);
  if (tile.packed) {
    return tile.packed;
  }
  /* Each channel's bytes together (all the reds' low bytes, then their high bytes, ...): paint changes slowly, so
   * they repeat and deflate far better than pixels in turn. */
  const size_t n = size_t(TILE_PIXELS);
  std::string planes(n * 8, '\0');
  for (size_t i = 0; i < n; i++) {
    for (size_t c = 0; c < 4; c++) {
      const uint16_t v = tile.rgba[i * 4 + c];
      planes[(c * 2) * n + i] = char(v & 0xff);
      planes[(c * 2 + 1) * n + i] = char(v >> 8);
    }
  }
  mz_ulong size = mz_compressBound(mz_ulong(planes.size()));
  std::string out(8 + size_t(size), '\0');
  const uint32_t header[2] = {PACK_MAGIC, uint32_t(RASTER_TILE)};
  std::memcpy(out.data(), header, 8);
  if (mz_compress2(reinterpret_cast<unsigned char *>(out.data() + 8), &size,
                   reinterpret_cast<const unsigned char *>(planes.data()), mz_ulong(planes.size()), MZ_BEST_SPEED) != MZ_OK)
  {
    return nullptr;
  }
  out.resize(8 + size_t(size));
  tile.packed = std::make_shared<const std::string>(std::move(out));
  return tile.packed;
}

RasterTilePtr raster_tile_unpack(const std::string &bytes)
{
  uint32_t header[2];
  if (bytes.size() < 8) {
    return nullptr;
  }
  std::memcpy(header, bytes.data(), 8);
  if (header[0] != PACK_MAGIC || header[1] != uint32_t(RASTER_TILE)) {
    return nullptr;
  }
  const size_t n = size_t(TILE_PIXELS);
  std::string planes(n * 8, '\0');
  mz_ulong size = mz_ulong(planes.size());
  if (mz_uncompress(reinterpret_cast<unsigned char *>(planes.data()), &size,
                    reinterpret_cast<const unsigned char *>(bytes.data() + 8), mz_ulong(bytes.size() - 8)) != MZ_OK ||
      size != planes.size())
  {
    return nullptr;
  }
  auto tile = std::make_shared<RasterTile>();
  tile->rgba.resize(n * 4);
  bool any = false;
  for (size_t i = 0; i < n; i++) {
    for (size_t c = 0; c < 4; c++) {
      const uint16_t v = uint16_t(uint8_t(planes[(c * 2) * n + i]) | (uint16_t(uint8_t(planes[(c * 2 + 1) * n + i])) << 8));
      tile->rgba[i * 4 + c] = v;
    }
    any = any || (tile->rgba[i * 4 + 3] & 0x7fffu) != 0;
  }
  if (!any) {
    return nullptr;
  }
  tile->serial = g_tile_serial.fetch_add(1);
  /* Saved again as it came. */
  tile->packed = std::make_shared<const std::string>(bytes);
  tile_register(tile);
  return tile;
}

}  // namespace oanim
