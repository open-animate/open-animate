#include "wm/pen_input.hh"

#include <SDL3/SDL.h>

#ifdef _WIN32
#  include <windows.h>

#  include <windowsx.h>
#endif

#include <algorithm>
#include <cmath>

#include "wm/input_log.hh"
#include "wm/pen_wintab.hh"

namespace oanim {

static SDL_Window *g_window = nullptr;
#ifdef _WIN32
static HWND g_hwnd = nullptr;
#endif
static bool g_seen = false;
static TabletApi g_api = TabletApi::Automatic;
/* When Windows Ink last sent a pen, and whether the last sample was WinTab's. */
static double g_ink_time = -1e9;
static bool g_from_wintab = false;
/* Automatic: WinTab's samples are left alone this long (seconds) after Windows Ink's, a driver sending both. */
static constexpr double INK_WINS_SECONDS = 1.0;
static TabletState g_state;
static std::vector<PenSample> g_stroke;
static uint64_t g_stroke_id = 0;
/* The touch before, kept for a press that still holds to take the end of (pen_touch_take). */
static std::vector<PenSample> g_previous;
static uint64_t g_previous_id = 0;
static double g_began = 0.0, g_ended = 0.0;
#ifdef _WIN32
/* The tablet's area in HIMETRIC and the screen's it maps onto, read again at each touch (the
 * displays may have changed). */
static HANDLE g_device = nullptr;
static RECT g_device_rect = {}, g_display_rect = {};
static bool g_rects = false;
#endif
/* A touch long enough for a whole drawing, and never more (nobody taking the samples). */
static constexpr size_t MAX_SAMPLES = 1 << 17;

#ifdef _WIN32
static double seconds_per_tick()
{
  static const double s = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return 1.0 / double(f.QuadPart);
  }();
  return s;
}

double pen_now()
{
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return double(c.QuadPart) * seconds_per_tick();
}

/* A place on the screen in the window, as ImGui counts. */
static void screen_to_window(double x, double y, PenSample *s)
{
  POINT origin = {0, 0};
  ClientToScreen(g_hwnd, &origin);
  RECT client = {};
  GetClientRect(g_hwnd, &client);
  int w = 0, h = 0;
  SDL_GetWindowSize(g_window, &w, &h);
  /* The window's pixels to its size as SDL (and ImGui) count it. */
  const double sx = client.right > 0 ? double(w) / double(client.right) : 1.0;
  const double sy = client.bottom > 0 ? double(h) / double(client.bottom) : 1.0;
  s->x = float((x - origin.x) * sx);
  s->y = float((y - origin.y) * sy);
}

#else

/* The clock SDL's events are timed by. */
double pen_now()
{
  return double(SDL_GetTicksNS()) * 1e-9;
}

static void screen_to_window(double x, double y, PenSample *s)
{
  int wx = 0, wy = 0;
  if (g_window) {
    SDL_GetWindowPosition(g_window, &wx, &wy);
  }
  s->x = float(x - wx);
  s->y = float(y - wy);
}
#endif

#ifdef _WIN32
/* Where a pen sample is in the window, as ImGui counts. The pixel position is whole pixels; the
 * HIMETRIC one, mapped through the tablet's rectangles, keeps the tablet's finer steps (slow strokes
 * otherwise come out stepped), and is used when it lands on the same pixel (some drivers map it oddly). */
static void place(const POINTER_INFO &p, PenSample *s)
{
  double x = p.ptPixelLocation.x, y = p.ptPixelLocation.y;
  if (!g_rects || g_device != p.sourceDevice) {
    g_device = p.sourceDevice;
    g_rects = GetPointerDeviceRects(p.sourceDevice, &g_device_rect, &g_display_rect) &&
              g_device_rect.right > g_device_rect.left && g_device_rect.bottom > g_device_rect.top;
  }
  if (g_rects) {
    const double fx = g_display_rect.left + double(p.ptHimetricLocation.x - g_device_rect.left) *
                                                double(g_display_rect.right - g_display_rect.left) /
                                                double(g_device_rect.right - g_device_rect.left);
    const double fy = g_display_rect.top + double(p.ptHimetricLocation.y - g_device_rect.top) *
                                               double(g_display_rect.bottom - g_display_rect.top) /
                                               double(g_device_rect.bottom - g_device_rect.top);
    if (std::abs(fx - x) < 1.5 && std::abs(fy - y) < 1.5) {
      x = fx;
      y = fy;
    }
  }
  screen_to_window(x, y, s);
}

#endif

/* The next sample, whichever API it came through. */
static void take_sample(const PenSample &s, bool touching, bool in_range)
{
  g_state.samples++;
  g_state.in_range = in_range;
  g_state.eraser = s.eraser;
  g_state.pressure = touching ? s.pressure : 0.0f;
  g_state.tilt_x = s.tilt_x;
  g_state.tilt_y = s.tilt_y;
  if (touching && !g_state.touching) {
    g_previous.swap(g_stroke);
    g_previous_id = g_stroke_id;
    g_stroke.clear();
    g_stroke_id++;
    g_began = s.time;
    g_ended = 0.0;
  }
  if (touching && g_stroke.size() < MAX_SAMPLES) {
    g_stroke.push_back(s);
  }
  if (!touching && g_state.touching) {
    g_ended = s.time;
  }
  g_state.touching = touching;
}

#ifdef _WIN32
static void take(const POINTER_PEN_INFO &info)
{
  const POINTER_INFO &p = info.pointerInfo;
  const bool touching = (p.pointerFlags & POINTER_FLAG_INCONTACT) != 0;
  if (touching && !g_state.touching) {
    g_rects = false;
  }
  PenSample s;
  place(p, &s);
  s.pressure = (info.penMask & PEN_MASK_PRESSURE) ? std::clamp(float(info.pressure) / 1024.0f, 0.0f, 1.0f) : 1.0f;
  s.tilt_x = (info.penMask & PEN_MASK_TILT_X) ? float(info.tiltX) : 0.0f;
  s.tilt_y = (info.penMask & PEN_MASK_TILT_Y) ? float(info.tiltY) : 0.0f;
  s.eraser = (info.penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) != 0;
  s.time = p.PerformanceCount ? double(p.PerformanceCount) * seconds_per_tick() : pen_now();
  take_sample(s, touching, (p.pointerFlags & POINTER_FLAG_INRANGE) != 0 && !(p.pointerFlags & POINTER_FLAG_CANCELED));
}

#endif

void pen_input_wintab_sample(double screen_x, double screen_y, const PenSample &sample, bool touching, bool in_range)
{
  if (g_api == TabletApi::Automatic && pen_now() - g_ink_time < INK_WINS_SECONDS) {
    return;
  }
  g_from_wintab = true;
  PenSample s = sample;
  screen_to_window(screen_x, screen_y, &s);
  take_sample(s, touching, in_range);
}

void pen_input_wintab_left()
{
  if (g_from_wintab) {
    PenSample s;
    s.pressure = 0.0f;
    s.time = pen_now();
    take_sample(s, false, false);
  }
}

#ifdef _WIN32

/* Every message the window gets, before SDL handles it (which it then does as usual). A pen's pointer
 * message carries the samples coalesced into it as its history, newest first. */
/* The mouse and pointer messages, for the input log (wm/input_log.hh). */
static void log_message(const MSG &msg)
{
  const char *what = nullptr;
  switch (msg.message) {
    case WM_MOUSEMOVE: what = "WM_MOUSEMOVE"; break;
    case WM_LBUTTONDOWN: what = "WM_LBUTTONDOWN"; break;
    case WM_LBUTTONUP: what = "WM_LBUTTONUP"; break;
    case WM_RBUTTONDOWN: what = "WM_RBUTTONDOWN"; break;
    case WM_RBUTTONUP: what = "WM_RBUTTONUP"; break;
    case WM_MOUSELEAVE: what = "WM_MOUSELEAVE"; break;
    case WM_POINTERDOWN: what = "WM_POINTERDOWN"; break;
    case WM_POINTERUP: what = "WM_POINTERUP"; break;
    case WM_POINTERUPDATE: what = "WM_POINTERUPDATE"; break;
    case WM_POINTERENTER: what = "WM_POINTERENTER"; break;
    case WM_POINTERLEAVE: what = "WM_POINTERLEAVE"; break;
    case WM_SETFOCUS: what = "WM_SETFOCUS"; break;
    case WM_KILLFOCUS: what = "WM_KILLFOCUS"; break;
    case WM_CAPTURECHANGED: what = "WM_CAPTURECHANGED"; break;
    default: return;
  }
  const bool pointer = msg.message >= WM_POINTERUPDATE && msg.message <= WM_POINTERLEAVE;
  float x = float(GET_X_LPARAM(msg.lParam)), y = float(GET_Y_LPARAM(msg.lParam));
  uint64_t which = 0;
  int type = 0;
  if (pointer) {
    /* A pointer message's place is the screen's. */
    POINT at = {LONG(x), LONG(y)};
    ScreenToClient(msg.hwnd, &at);
    x = float(at.x);
    y = float(at.y);
    which = GET_POINTERID_WPARAM(msg.wParam);
    POINTER_INPUT_TYPE t = PT_POINTER;
    type = GetPointerType(UINT32(which), &t) ? int(t) : 0;
  }
  input_log_add(what, which, x, y, type, uint32_t(GetMessageExtraInfo()));
}

static bool SDLCALL pen_hook(void * /*userdata*/, MSG *msg)
{
  const UINT m = msg->message;
  if (msg->hwnd == g_hwnd) {
    wintab_message(m, msg->wParam, msg->lParam);
    if (input_log_on()) {
      log_message(*msg);
    }
  }
  if ((m != WM_POINTERDOWN && m != WM_POINTERUPDATE && m != WM_POINTERUP) || msg->hwnd != g_hwnd) {
    return true;
  }
  /* WinTab picked: the same pen comes through there. */
  if (g_api == TabletApi::WinTab && wintab_started()) {
    return true;
  }
  const UINT32 id = GET_POINTERID_WPARAM(msg->wParam);
  POINTER_INPUT_TYPE type = PT_POINTER;
  POINTER_PEN_INFO info = {};
  if (!GetPointerType(id, &type) || type != PT_PEN || !GetPointerPenInfo(id, &info)) {
    return true;
  }
  g_seen = true;
  g_ink_time = pen_now();
  g_from_wintab = false;
  UINT32 count = std::max<UINT32>(info.pointerInfo.historyCount, 1);
  std::vector<POINTER_PEN_INFO> history(count);
  if (count > 1 && GetPointerPenInfoHistory(id, &count, history.data()) && count > 0) {
    for (UINT32 i = count; i-- > 0;) {
      take(history[i]);
    }
  }
  else {
    take(info);
  }
  return true;
}

void pen_input_install(SDL_Window *window)
{
  g_window = window;
  g_hwnd = static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  if (g_hwnd) {
    SDL_SetWindowsMessageHook(pen_hook, nullptr);
  }
}

#else

/* The pen as SDL tells it, an event for each thing that changed (its place, its pressure, each way it leans): those of
 * one moment are one sample. Heard as they are queued, so none waits for a frame. */
static bool SDLCALL pen_watch(void * /*userdata*/, SDL_Event *event)
{
  static PenSample pen;
  static bool touching = false;
  static double sampled = -1.0;
  switch (event->type) {
    case SDL_EVENT_PEN_PROXIMITY_IN:
      pen = {};
      touching = false;
      break;
    case SDL_EVENT_PEN_PROXIMITY_OUT:
      touching = false;
      break;
    case SDL_EVENT_PEN_DOWN:
    case SDL_EVENT_PEN_UP:
      touching = event->type == SDL_EVENT_PEN_DOWN;
      pen.eraser = event->ptouch.eraser;
      pen.x = event->ptouch.x;
      pen.y = event->ptouch.y;
      break;
    case SDL_EVENT_PEN_MOTION:
      pen.eraser = (event->pmotion.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
      pen.x = event->pmotion.x;
      pen.y = event->pmotion.y;
      break;
    case SDL_EVENT_PEN_AXIS:
      if (event->paxis.axis == SDL_PEN_AXIS_PRESSURE) {
        pen.pressure = std::clamp(event->paxis.value, 0.0f, 1.0f);
      }
      else if (event->paxis.axis == SDL_PEN_AXIS_XTILT) {
        pen.tilt_x = event->paxis.value;
      }
      else if (event->paxis.axis == SDL_PEN_AXIS_YTILT) {
        pen.tilt_y = event->paxis.value;
      }
      break;
    default:
      return true;
  }
  g_seen = true;
  g_from_wintab = false;
  pen.time = double(event->common.timestamp) * 1e-9;
  const bool same = touching && g_state.touching && !g_stroke.empty() && pen.time - sampled < 1e-4;
  if (same) {
    g_stroke.pop_back();
  }
  sampled = pen.time;
  take_sample(pen, touching, event->type != SDL_EVENT_PEN_PROXIMITY_OUT);
  return true;
}

void pen_input_install(SDL_Window *window)
{
  g_window = window;
  SDL_AddEventWatch(pen_watch, nullptr);
}

#endif

bool pen_input_seen()
{
  return g_seen;
}

void pen_input_set_api(TabletApi api)
{
  g_api = api;
  if (api == TabletApi::WindowsInk) {
    wintab_stop();
  }
#ifdef _WIN32
  else if (g_hwnd) {
    wintab_start(g_hwnd);
  }
#endif
}

TabletApi pen_input_api()
{
  return g_api;
}

bool pen_input_from_wintab()
{
  return g_from_wintab;
}

const TabletState &tablet_state()
{
  return g_state;
}

const std::vector<PenSample> &pen_stroke()
{
  return g_stroke;
}

uint64_t pen_stroke_id()
{
  return g_stroke_id;
}

double pen_stroke_began()
{
  return g_began;
}

double pen_stroke_ended()
{
  return g_ended;
}

void pen_touch_take(uint64_t *touch, size_t *taken, bool held, std::vector<PenSample> &r_samples)
{
  r_samples.clear();
  if (*touch == 0) {
    return;
  }
  const auto rest = [&](const std::vector<PenSample> &samples) {
    for (size_t i = *taken; i < samples.size(); i++) {
      r_samples.push_back(samples[i]);
    }
  };
  if (*touch != g_stroke_id) {
    if (!held || *touch > g_stroke_id) {
      return;
    }
    if (*touch == g_previous_id) {
      rest(g_previous);
    }
    *touch = g_stroke_id;
    *taken = 0;
  }
  rest(g_stroke);
  *taken = g_stroke.size();
}

void pen_simulate_down(bool eraser)
{
  g_previous.swap(g_stroke);
  g_previous_id = g_stroke_id;
  g_stroke.clear();
  g_stroke_id++;
  g_began = pen_now();
  g_ended = 0.0;
  g_state.in_range = g_state.touching = true;
  g_state.eraser = eraser;
}

void pen_simulate_sample(const PenSample &sample)
{
  PenSample s = sample;
  s.eraser = g_state.eraser;
  if (s.time <= 0.0) {
    s.time = pen_now();
  }
  g_state.pressure = s.pressure;
  g_state.tilt_x = s.tilt_x;
  g_state.tilt_y = s.tilt_y;
  if (g_stroke.size() < MAX_SAMPLES) {
    g_stroke.push_back(s);
  }
}

void pen_simulate_up()
{
  g_ended = pen_now();
  g_state.touching = false;
  g_state.pressure = 0.0f;
}

PenSample pen_predict(const std::vector<PenSample> &samples, double ahead, float max_pixels)
{
  if (samples.empty()) {
    return {};
  }
  PenSample last = samples.back();
  if (samples.size() < 3 || ahead <= 0.0) {
    return last;
  }
  /* The pen's way over its last 25 ms (at least its last three samples), as a parabola in time fitted to them: its
   * speed and how it turns now. A straight guess stuck out of every curve the pen was drawing. */
  size_t from = samples.size() - 1;
  while (from > 0 && last.time - samples[from - 1].time <= 0.025) {
    from--;
  }
  from = std::min(from, samples.size() - 3);
  double s[5] = {}, sx[3] = {}, sy[3] = {};
  for (size_t i = from; i < samples.size(); i++) {
    const double u = samples[i].time - last.time;
    const double x = samples[i].x - last.x, y = samples[i].y - last.y;
    double pu = 1.0;
    for (int k = 0; k < 5; k++) {
      if (k < 3) {
        sx[k] += x * pu;
        sy[k] += y * pu;
      }
      s[k] += pu;
      pu *= u;
    }
  }
  const auto det3 = [](const double m[3][3]) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  };
  const double normal[3][3] = {{s[0], s[1], s[2]}, {s[1], s[2], s[3]}, {s[2], s[3], s[4]}};
  const double d = det3(normal);
  /* Samples at one moment (a pen with no clock), or too close in time to tell a turn: no guess. */
  if (!(std::abs(d) > 1e-30) || last.time - samples[from].time <= 1e-4) {
    return last;
  }
  /* Cramer's rule for the parabola's slope (column 1) and bend (column 2). */
  const auto solve = [&](const double r[3], int column) {
    double m[3][3];
    for (int i = 0; i < 3; i++) {
      for (int j = 0; j < 3; j++) {
        m[i][j] = j == column ? r[i] : normal[i][j];
      }
    }
    return det3(m) / d;
  };
  const double vx = solve(sx, 1), vy = solve(sy, 1);
  const double ax = 2.0 * solve(sx, 2), ay = 2.0 * solve(sy, 2);
  const double speed = std::sqrt(vx * vx + vy * vy);
  /* Slower than this (pixels a second), a guess shows as wobble rather than keeping up. */
  if (!(speed >= 150.0)) {
    return last;
  }
  /* Along the arc it is turning on (radians a second), less far the tighter it turns, where a guess is least sure. */
  const double turn = (vx * ay - vy * ax) / (speed * speed);
  const double time = ahead / (1.0 + std::abs(turn) * ahead);
  const double dist = std::min(speed * time, double(max_pixels));
  const double quarter = 1.5707963267948966;
  const double angle = std::clamp(turn * time, -quarter, quarter);
  const double heading = std::atan2(vy, vx);
  double dx = std::cos(heading) * dist, dy = std::sin(heading) * dist;
  if (std::abs(angle) > 1e-6) {
    const double r = dist / angle;
    dx = r * (std::sin(heading + angle) - std::sin(heading));
    dy = -r * (std::cos(heading + angle) - std::cos(heading));
  }
  last.x += float(dx);
  last.y += float(dy);
  last.time += ahead;
  return last;
}

}  // namespace oanim
