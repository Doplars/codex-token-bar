#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A00000C
#ifndef _UNICODE
#define _UNICODE
#endif
#include "host.hpp"
#include "render.hpp"
#include "session.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iomanip>
#include <optional>
#include <shellapi.h>
#include <shlobj.h>
#include <sstream>

struct Snapshot {
  HWND target{};
  bool hasGeometry{};
  RECT relBounds{}, relGap{};
  bool hasGap{};
  int hostTheme = -1;
  int hostLang = -1;
  std::string active;
  Ledger ledger;
  uint64_t dataVersion{};
};

Binding *binding =
    new Binding; // Process-lifetime storage for the blocking IPC reader.
HWND strip, panel, owner;
struct Layer {
  gfx::Surface surface;
  bool dirty = true;
  int dpi{}, x{}, y{}, opacity{-1};
};
Layer Lstrip, Lpanel;

int currentDpi = 0;
bool lightTheme = false;
std::wstring summary = L"等待识别会话";
Ledger uiLedger;
std::string uiActive;
uint64_t uiDataVersion = 0;
bool expanded = false, preview = false, hidden = false, menuOpen = false;
ULONGLONG previewDelay{};
int alpha = 235, historyOffset = 0;
DWORD hostPid{};
HANDLE hostProcess{};
bool everSawHost = false;
ULONGLONG born{}, lastDiscovery{}, emptySince{};
std::vector<HWND> windows;
fs::path prefs;

constexpr UINT timerId = 1;
constexpr UINT moveMessage = WM_APP + 1;
constexpr UINT snapshotMessage = WM_APP + 2;
HWINEVENTHOOK motionHook{};
bool moveQueued{};

std::mutex stateMutex;
std::condition_variable workerCv;
std::atomic<bool> stopWorker{false};
HWND desiredTarget{};
size_t desiredHostCount{};
bool workerDirty = false;
const BYTE kAlphas[]={255,230,204,179};
const char *const kThemes[]={"codex","system","light","dark"};
const char *const kLangs[]={"codex","system","zh","en"};
int themeMode=0, langMode=0;
bool systemLight=false, systemZh=true, zhUI=true;
inline const wchar_t *T(const wchar_t *zh, const wchar_t *en) {
  return zhUI ? zh : en;
}
bool querySystemZh() {
  return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
}
struct Prefs { int alpha; bool hidden; int theme; int lang; };
std::optional<Prefs> pendingPrefs;
constexpr UINT prefsMessage = WM_APP + 3;
Snapshot sharedSnapshot;

void CALLBACK moved(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG,
                    DWORD, DWORD) {
  if (window == owner && object == OBJID_WINDOW && !moveQueued) {
    moveQueued = PostMessageW(strip, moveMessage, 0, 0) != FALSE;
  }
}

bool queryLightTheme() {
  DWORD value = 0, size = sizeof(value);
  if (RegGetValueW(
          HKEY_CURRENT_USER,
          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
          L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value,
          &size) == ERROR_SUCCESS)
    return value != 0;
  return false;
}

std::wstring number(int64_t n) {
  if (n < 1000)
    return std::to_wstring(n);
  std::wostringstream s;
  s << std::fixed << std::setprecision(1) << (n >= 1000000 ? n / 1e6 : n / 1e3)
    << (n >= 1000000 ? L"M" : L"K");
  return s.str();
}

std::wstring percent(int64_t n, int64_t d) {
  return d > 0 ? std::to_wstring(std::llround(100.0 * n / d)) + L"%" : L"—";
}

constexpr float kBarH=18, kStripPadX=6;
enum Ink { InkText, InkText2, InkText3, InkAccent, InkLevel };
struct Run { std::wstring s; Ink ink = InkText; bool bold = false; };
struct Segment {
  int priority = 0;            // higher = dropped first
  bool liveDot = false;        // accent dot: turn in progress
  bool ctxBar = false;         // 30x4 mini progress bar
  std::vector<Run> runs;
  float width = 0;             // measured, DIP
};
std::vector<Segment> segments;
double ctxRatio = 0;

constexpr float kDot = 5, kDotGap = 5, kMiniBar = 30, kMiniGap = 6, kSep = 21;

float measureSegment(Segment &g) {
  float w = 0;
  if (g.liveDot) w += kDot + kDotGap;
  if (g.ctxBar) w += kMiniBar + kMiniGap;
  for (auto &r : g.runs)
    w += gfx::measure(r.s, r.bold ? gfx::fStripBold.Get() : gfx::fStrip.Get());
  return g.width = w;
}

void formatSummary() {
  segments.clear();
  const auto &l = uiLedger;
  auto single = [](const wchar_t *s) {
    Segment g; g.runs = {{s, InkText2}}; segments.push_back(g);
  };
  if (uiActive.empty()) single(T(L"等待识别会话", L"Waiting for session"));
  else if (!l.seen) single(T(L"等待用量快照", L"Waiting for usage"));
  else {
    const Turn *t = l.turns.empty() ? nullptr : &l.turns.back();
    bool valid = t && t->known && t->counted;
    bool live = t && !t->done;
    ctxRatio = l.limit > 0 ? double(l.context) / l.limit : 0;

    Segment turn; turn.priority = 0; turn.liveDot = live;
    turn.runs.push_back({live ? T(L"本轮 ", L"Turn ") : T(L"上轮 ", L"Last "), InkText2});
    if (valid) {
      turn.runs.push_back({L"↑", InkText3});
      turn.runs.push_back({number(t->usage.in)});
      turn.runs.push_back({L" ↓", InkText3});
      turn.runs.push_back({number(t->usage.out)});
    } else turn.runs.push_back({L"—", InkText3});

    Segment session; session.priority = 2;
    session.runs = {{T(L"会话 ", L"Session "), InkText2}, {number(l.cumulative.total)}};

    Segment speed; speed.priority = 3;
    if (t && t->speed > 0) speed.runs.push_back({std::to_wstring(std::llround(t->speed))});
    else speed.runs.push_back({L"—", InkText3});
    speed.runs.push_back({L" tok/s", InkText2});

    Segment ctx; ctx.priority = 1;
    if (l.limit > 0) {
      bool alert = ctxRatio >= .8;
      ctx.ctxBar = true;
      ctx.runs = {{percent(l.context, l.limit), alert ? InkLevel : InkText, alert},
                  {L" " + number(l.context) + L"/" + number(l.limit), InkText3}};
    } else ctx.runs = {{T(L"上下文 ", L"Context "), InkText2}, {number(l.context)}};

    Segment cache; cache.priority = 4;
    cache.runs = {{T(L"缓存 ", L"Cache "), InkText2},
                  {valid ? percent(t->usage.cache, t->usage.in) : L"—"}};

    segments = {turn, session, speed, ctx, cache}; // display order
  }
  summary.clear();
  for (auto &g : segments) {
    measureSegment(g);
    if (!summary.empty()) summary += L"  ·  ";
    for (auto &r : g.runs) summary += r.s;
  }
}

// Returns the visible flags and total width (DIP) for an available width.
float fitSegments(float avail, std::vector<bool> &visible) {
  visible.assign(segments.size(), true);
  auto total = [&] {
    float w = 0; int n = 0;
    for (size_t i = 0; i < segments.size(); ++i)
      if (visible[i]) { w += segments[i].width; ++n; }
    return w + std::max(0, n - 1) * kSep;
  };
  float w = total();
  while (w > avail) {
    int drop = -1, count = 0;
    for (size_t i = 0; i < segments.size(); ++i)
      if (visible[i]) {
        ++count;
        if (drop < 0 || segments[i].priority > segments[drop].priority) drop = int(i);
      }
    if (count <= 1) return std::min(w, avail); // last one: clip with ellipsis
    visible[drop] = false;
    w = total();
  }
  return w;
}

// ============================================================================
// E. Layout (replaces the placement tail of refresh(), from `int dpi = ...`)
// ============================================================================
struct BarLayout { bool ok = false; RECT strip{}; float contentW = 0;
                   std::vector<bool> visible; };
BarLayout barLayout;

BarLayout layoutBar(const RECT &client, const RECT &card, bool hasGap,
                    const RECT &gap, int dpi) {
  BarLayout out;
  auto dip = [dpi](float n) { return int(std::lround(n * dpi / 96.f)); };
  float scale = dpi / 96.f;
  int h = dip(kBarH), slotL, slotR, y;
  if (hasGap && gap.right - gap.left >= dip(120)) {
    slotL = gap.left + dip(10);
    slotR = gap.right - dip(10);
    y = (gap.top + gap.bottom) / 2 - h / 2;
  } else { // fallback: below the card (previous behaviour)
    int avail = client.bottom - card.bottom;
    h = avail >= dip(12) ? std::min(dip(kBarH), avail) : dip(16);
    y = avail >= dip(12) ? card.bottom : std::max(int(client.top), int(client.bottom) - h);
    slotL = card.left + dip(16);
    slotR = card.right - dip(16);
  }
  if (slotR - slotL < dip(60)) return out;
  float availDip = std::max(24.f, (slotR - slotL) / scale - 2 * kStripPadX);
  out.contentW = hidden ? 16.f : fitSegments(availDip, out.visible);
  int stripW = int(std::ceil((out.contentW + 2 * kStripPadX) * scale)) + 1;
  stripW = std::min(stripW, slotR - slotL);
  int center = (card.left + card.right) / 2;
  int x0 = std::clamp(center - stripW / 2, slotL, slotR - stripW);
  out.strip = {x0, y, x0 + stripW, y + h};
  out.ok = true;
  return out;
}

D2D1_COLOR_F inkColor(const gfx::Palette &p, Ink ink) {
  switch (ink) {
  case InkText2: return p.text2;
  case InkText3: return p.text3;
  case InkAccent: return p.accent;
  case InkLevel: return gfx::levelColor(p, ctxRatio);
  default: return p.text;
  }
}

bool stripHover=false, panelKpi=true;

void renderStrip(ID2D1RenderTarget *rt, float W, float H) {
  auto p = gfx::palette(lightTheme);
  gfx::fillRound(rt, {0, 0, W, H}, H / 2, {0, 0, 0, 1 / 255.f}); // keep hit area
  if (expanded) gfx::fillRound(rt, {0, 0, W, H}, H / 2, p.accentSoft);
  else if (stripHover || preview) gfx::fillRound(rt, {0, 0, W, H}, H / 2, p.hover);
  if (hidden) {
    gfx::text(rt, L"···", gfx::fStrip.Get(), 0, 0, W, H,
              expanded ? p.accent : p.text2, gfx::Align::Center, false);
    return;
  }
  float x = kStripPadX, right = std::max(kStripPadX + 1.f, W - kStripPadX);
  bool first = true;
  for (size_t i = 0; i < segments.size(); ++i) {
    if (i < barLayout.visible.size() && !barLayout.visible[i]) continue;
    auto &g = segments[i];
    if (!first) {
      gfx::dot(rt, x + kSep / 2, H / 2, 3, {p.text3.r, p.text3.g, p.text3.b, .55f});
      x += kSep;
    }
    first = false;
    if (g.liveDot) { gfx::dot(rt, x + kDot / 2, H / 2, kDot, p.accent); x += kDot + kDotGap; }
    if (g.ctxBar) {
      gfx::bar(rt, x, H / 2 - 2, kMiniBar, 4, ctxRatio, p.track, gfx::levelColor(p, ctxRatio));
      x += kMiniBar + kMiniGap;
    }
    for (auto &r : g.runs) {
      auto *f = r.bold ? gfx::fStripBold.Get() : gfx::fStrip.Get();
      x += gfx::text(rt, r.s, f, x, 0, std::max(1.f, right - x), H, inkColor(p, r.ink),
                     gfx::Align::Left, true);
      if (x >= right) return;
    }
  }
}

int panelRows=8;
float panelCardW=400, panelCardH=300;
ULONGLONG lastHoverTick{},fadeStart{};
constexpr UINT fadeTimer=2;
BYTE panelAlpha() {
  if (!fadeStart) return 255;
  double t = std::min(1.0, (GetTickCount64() - fadeStart) / 120.0);
  return BYTE(255 * (1 - (1 - t) * (1 - t))); // ease-out
}

struct PanelLayout { bool ok = false; bool kpi = true; int rows = 0;
                     RECT window{}; float cardW = 0, cardH = 0; };

PanelLayout layoutPanel(const RECT &client, const RECT &card, const RECT &stripRc,
                        int dpi, int turns, bool waiting) {
  PanelLayout p;
  float scale = dpi / 96.f;
  auto px = [scale](float d) { return int(std::lround(d * scale)); };
  int anchorTop = stripRc.top;
  float availH = (anchorTop - client.top) / scale - 8 - 4 - 10; // gap, edge, top margin
  if (waiting) {
    p.kpi = false;
    p.rows = 0;
    p.cardH = 96.f;
    if (availH < p.cardH) return p;
  } else {
    float fixedNoKpi = 12 + 22 + 10 + 18 + 6 + 1 + 6 + 14 + 10;
    float fixed = fixedNoKpi + 71 + 10;
    int want = std::clamp(turns, 1, 8);
    auto fit = [&](float f) { return std::min(want, int((availH - f) / 22)); };
    p.rows = fit(fixed);
    if (p.rows < 1) { p.kpi = false; p.rows = fit(fixedNoKpi); }
    if (p.rows < 1) return p;
    p.cardH = (p.kpi ? fixed : fixedNoKpi) + p.rows * 22;
  }
  p.cardW = std::min(400.f, (card.right - card.left) / scale);
  int cw = px(p.cardW), ch = px(p.cardH), m = px(10), mb = px(8);
  int ac = (stripRc.left + stripRc.right) / 2;
  int left = std::clamp(ac - cw / 2, int(card.left), int(card.right) - cw);
  int bottom = anchorTop;                        // directly above the status bar
  p.window = {left - m, bottom - mb - ch - m, left + cw + m, bottom};
  p.ok = true;
  return p;
}

void hide() {
  if (stripHover || preview) Lstrip.dirty = true;
  stripHover = preview = false;
  lastHoverTick = 0;
  ShowWindow(strip, SW_HIDE);
  ShowWindow(panel, SW_HIDE);
}

void drawLayer(HWND, ID2D1RenderTarget*, float, float);

void place(HWND w, int x, int y, int width, int height) {
  Layer &layer = w == strip ? Lstrip : Lpanel;
  auto &surface = layer.surface;
  int opacity = w == panel ? panelAlpha() : alpha;
  if (layer.dirty || width != surface.w || height != surface.h || layer.dpi != currentDpi) {
    layer.dirty = true;
    auto *rt = surface.begin(width, height, currentDpi);
    if (!rt) return;
    drawLayer(w, rt, width * 96.f / currentDpi, height * 96.f / currentDpi);
    if (!surface.end()) return;
    if(w==panel) surface.clampAlpha(8);
    if (!surface.present(w, x, y, BYTE(opacity))) return;
    layer.dirty = false;
    layer.dpi = currentDpi;
  } else if (layer.opacity != opacity) {
    if (!surface.present(w, x, y, BYTE(opacity))) return;
  } else if (layer.x != x || layer.y != y) {
    SetWindowPos(w, HWND_TOPMOST, x, y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
  }
  layer.x = x; layer.y = y; layer.opacity = opacity;
  if (!IsWindowVisible(w))
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
}

static int sampleHostTheme(HWND target, const RECT &card) {

  int dpi = GetDpiForWindow(target);
  int inset = MulDiv(5, dpi > 0 ? dpi : 96, 96);
  // Card background just above its bottom edge (below the toolbar row and strip).
  POINT pts[2] = {
      {(card.left + card.right) / 2, card.bottom - inset},
      {card.left + (card.right - card.left) / 4, card.bottom - inset}};
  HDC screen = GetDC(nullptr);
  if (!screen) return -1;
  int votes[2] = {0, 0}, valid = 0;
  for (auto p : pts) {
    if (GetAncestor(WindowFromPoint(p), GA_ROOT) != target) continue;
    COLORREF c = GetPixel(screen, p.x, p.y);
    if (c == CLR_INVALID) continue;
    double lum = .2126 * GetRValue(c) + .7152 * GetGValue(c) + .0722 * GetBValue(c);
    ++votes[lum >= 128 ? 1 : 0];
    ++valid;
  }
  ReleaseDC(nullptr, screen);
  if (valid == 0) return -1;
  if (votes[0] && votes[1]) return -2; // disagreement: keep previous value
  return votes[1] ? 1 : 0;
}

static void storePrefs(const Prefs &value) {
  auto temp = prefs;
  temp += L".tmp";
  std::ofstream file(temp, std::ios::binary | std::ios::trunc);
  if (!file) return;
  file << Json{{"alpha", value.alpha}, {"hidden", value.hidden},
               {"theme", kThemes[value.theme]}, {"lang", kLangs[value.lang]}};
  file.close();
  if (!file || !MoveFileExW(temp.c_str(), prefs.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    DeleteFileW(temp.c_str());
}

void workerLoop() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  int loadedAlpha = 255, loadedTheme=0, loadedLang=0;
  bool loadedHidden = false;
  wchar_t local[MAX_PATH]{};
  if (SUCCEEDED(
          SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) {
    prefs = fs::path(local) / L"CodexComposerMeter.json";
    try {
      std::ifstream f(prefs);
      if (f) {
        auto j = Json::parse(f);
        int stored=j.value("alpha",255);
        for(int a:kAlphas) if(std::abs(a-stored)<std::abs(loadedAlpha-stored)) loadedAlpha=a;
        auto theme=j.value("theme",std::string("codex"));
        for(int i=0;i<4;++i) if(theme==kThemes[i]) loadedTheme=i;
        auto lang=j.value("lang",std::string("codex"));
        for(int i=0;i<4;++i) if(lang==kLangs[i]) loadedLang=i;
        loadedHidden = j.value("hidden", false);
      }
    } catch (const Json::exception &) {
    }
  }
  PostMessageW(strip, prefsMessage, loadedAlpha,
               (loadedLang<<3)|(loadedTheme<<1)|int(loadedHidden));
  Geometry geo;
  Titles titles;
  Tail tail;
  std::string currentActive;
  ULONGLONG lastUsagePoll = 0;
  ULONGLONG lastLocateTry = 0;
  ULONGLONG lastGoodGeoTime = 0;
  HWND lastGoodTarget{};
  RECT lastGoodRel{};
  RECT lastClient{}, relGap{};
  UINT lastDpi{};
  ULONGLONG lastValidTheme{};
  HWND sampledWindow{};
  ULONGLONG lastGapScan{}, lastThemeScan{};
  int hostTheme = -1, hostLang = -1;
  bool hasGap = false;
  uint64_t dataVersion = 0;

  for (;;) {
    std::optional<Prefs> writePrefs;
    HWND target{};
    size_t hostCount{};
    {
      std::unique_lock lock(stateMutex);
      workerCv.wait_for(lock, std::chrono::milliseconds(250), [&] {
        return stopWorker.load() || workerDirty;
      });
      writePrefs.swap(pendingPrefs);
      target = desiredTarget;
      hostCount = desiredHostCount;
      workerDirty = false;
    }

    if (writePrefs && !prefs.empty())
      storePrefs(*writePrefs);
    if (stopWorker.load()) break;
    if (!target || !IsWindow(target) || IsIconic(target)) {
      sampledWindow = nullptr;
      bool changed = false;
      {
        std::lock_guard lock(stateMutex);
        if (sharedSnapshot.hasGeometry || sharedSnapshot.target != target) {
          sharedSnapshot.target = target;
          sharedSnapshot.hasGeometry = false;
          sharedSnapshot.hasGap = false;
          sharedSnapshot.relGap = {};
          sharedSnapshot.hostTheme = -1;
          sharedSnapshot.hostLang = -1;
          changed = true;
        }
      }
      if (changed && strip)
        PostMessageW(strip, snapshotMessage, 0, 0);
      continue;
    }

    auto now = GetTickCount64();
    const RECT *hint = (lastGoodTarget == target) ? &lastGoodRel : nullptr;
    bool freshGeo = geo.update(target, hint);
    RECT client{};
    UINT dpi = GetDpiForWindow(target);
    bool clientValid = dpi && GetClientRect(target, &client);
    bool sameLayout = target == sampledWindow && clientValid &&
                      dpi == lastDpi && EqualRect(&client, &lastClient);
    bool hasGeo = freshGeo && clientValid;
    RECT rel{};
    if (hasGeo) {
      lastClient = client;
      lastDpi = dpi;
      {
        MapWindowPoints(target, nullptr, reinterpret_cast<POINT *>(&client), 2);
        rel.left = geo.bounds.left - client.left;
        rel.top = geo.bounds.top - client.top;
        rel.right = geo.bounds.right - client.left;
        rel.bottom = geo.bounds.bottom - client.top;
        bool switched = sampledWindow != target;
        if (switched) { hostTheme = -1; hostLang = -1; lastValidTheme = 0; }
        if (!sameLayout || !EqualRect(&lastGoodRel, &rel) || now-lastGapScan >= 2000) {
          RECT gap{};
          hasGap = geo.toolbarGap(gap, dpi);
          if (hasGap) OffsetRect(&gap, -client.left, -client.top);
          relGap = gap;
          if (geo.detectedLang >= 0) hostLang = geo.detectedLang;
          lastGapScan = now;
        }
        if (switched || now-lastThemeScan >= 1500) {
          int sampled = sampleHostTheme(target, geo.bounds);
          if (sampled >= 0) {
            hostTheme = sampled;
            lastValidTheme = now;
          } else if (now - lastValidTheme >= 4500) {
            hostTheme = -1;
          }
          lastThemeScan = now;
        }
        sampledWindow = target;
        lastGoodTarget = target;
        lastGoodRel = rel;
        lastGoodGeoTime = now;
      }
    } else if (sameLayout && now - lastGoodGeoTime <= 1500) {
      hasGeo = true;
      rel = lastGoodRel;
    }

    if (!hasGeo) {
      sampledWindow = nullptr;
      hasGap = false;
      relGap = {};
      hostTheme = -1;
      hostLang = -1;
    }
    bool dataChanged = false;
    if (hasGeo) {
      auto title = geo.title();
      auto id = titles.resolve(title);
      if (id.empty() && hostCount == 1)
        id = binding->current();

      if (id != currentActive) {
        currentActive = id;
        tail = {};
        lastUsagePoll = 0;
        lastLocateTry = 0;
        dataChanged = true;
      }

      if (now - lastUsagePoll >= 500) {
        lastUsagePoll = now;
        if (!currentActive.empty() && tail.path.empty() &&
            now - lastLocateTry >= 3000) {
          lastLocateTry = now;
          tail.path = locate(currentActive);
        }
        if (!tail.path.empty()) {
          auto prevOffset = tail.offset;
          auto prevSeen = tail.ledger.seen;
          tail.update();
          if (tail.offset != prevOffset || tail.ledger.seen != prevSeen)
            dataChanged = true;
        }
      }
    }

    bool notify = false;
    {
      std::lock_guard lock(stateMutex);
      bool geoChanged =
          sharedSnapshot.target != target ||
          sharedSnapshot.hasGeometry != hasGeo ||
          sharedSnapshot.hasGap != hasGap || !EqualRect(&sharedSnapshot.relGap, &relGap) ||
          sharedSnapshot.hostTheme != hostTheme ||
          sharedSnapshot.hostLang != hostLang ||
          (hasGeo && memcmp(&sharedSnapshot.relBounds, &rel, sizeof(RECT)) != 0);
      if (geoChanged) {
        sharedSnapshot.target = target;
        sharedSnapshot.hasGeometry = hasGeo;
        sharedSnapshot.relBounds = rel;
        sharedSnapshot.hasGap = hasGap;
        sharedSnapshot.relGap = relGap;
        sharedSnapshot.hostTheme = hostTheme;
        sharedSnapshot.hostLang = hostLang;
        notify = true;
      }
      if (dataChanged) {
        sharedSnapshot.active = currentActive;
        sharedSnapshot.ledger = tail.ledger;
        sharedSnapshot.dataVersion = ++dataVersion;
        notify = true;
      }
    }
    if (notify && strip)
      PostMessageW(strip, snapshotMessage, 0, 0);
  }

  geo.editor.Reset();
  geo.card.Reset();
  geo.document.Reset();
  geo.api.Reset();
  CoUninitialize();
}

void refresh() {
  auto now = GetTickCount64();
  if (now - lastDiscovery > 900) {
    windows = hosts();
    lastDiscovery = now;
    if (!windows.empty()) {
      everSawHost = true;
      emptySince = 0;
    } else if (everSawHost && emptySince == 0) {
      emptySince = now;
    }
    if (hostProcess && WaitForSingleObject(hostProcess, 0) == WAIT_OBJECT_0 &&
        windows.empty()) {
      PostQuitMessage(0);
      return;
    }
    if (everSawHost && !hostProcess && windows.empty() && emptySince &&
        now - emptySince > 3000) {
      PostQuitMessage(0);
      return;
    }
    if (!everSawHost && windows.empty() && now - born > 30000) {
      PostQuitMessage(0);
      return;
    }
  }

  if (!hostProcess && !windows.empty()) {
    DWORD pid{};
    GetWindowThreadProcessId(windows.front(), &pid);
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (h) {
      hostPid = pid;
      hostProcess = h;
    }
  }

  if (menuOpen)
    return;

  HWND fg = GetForegroundWindow();
  if (std::find(windows.begin(), windows.end(), fg) == windows.end() ||
      IsIconic(fg)) {
    hide();
    expanded = false;
    preview = false;
    {
      std::lock_guard lock(stateMutex);
      if (desiredTarget != nullptr) {
        desiredTarget = nullptr;
        desiredHostCount = windows.size();
        workerDirty = true;
        workerCv.notify_one();
      }
    }
    return;
  }

  if (owner != fg) {
    owner = fg;
    DWORD pid{};
    GetWindowThreadProcessId(fg, &pid);
    if (motionHook)
      UnhookWinEvent(motionHook);
    motionHook = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
        moved, pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (pid != hostPid) {
      HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
      if (h) {
        if (hostProcess)
          CloseHandle(hostProcess);
        hostPid = pid;
        hostProcess = h;
      }
    }
    expanded = false;
  }

  {
    std::lock_guard lock(stateMutex);
    if (desiredTarget != fg || desiredHostCount != windows.size()) {
      desiredTarget = fg;
      desiredHostCount = windows.size();
      workerDirty = true;
      workerCv.notify_one();
    }
  }

  Snapshot snap;
  {
    std::lock_guard lock(stateMutex);
    snap = sharedSnapshot;
  }

  bool light = themeMode==0 && snap.hostTheme>=0 ? snap.hostTheme==1 :
               themeMode==2 || (themeMode!=3 && systemLight);
  if(light!=lightTheme){lightTheme=light; Lstrip.dirty=Lpanel.dirty=true;}
  bool zh = langMode==0 && snap.hostLang>=0 ? snap.hostLang==1 :
            langMode==2 || (langMode!=3 && systemZh);
  bool langChanged = (zh != zhUI);
  if (langChanged) {
    zhUI = zh;
    Lstrip.dirty = Lpanel.dirty = true;
  }
  if (snap.dataVersion != uiDataVersion || langChanged) {
    bool dataUpdated = (snap.dataVersion != uiDataVersion);
    bool sessionSwitched = dataUpdated && (snap.active != uiActive);
    if (dataUpdated) {
      uiActive = snap.active;
      auto warningLevel = [](const Ledger &l) {
        if (l.limit <= 0) return 0;
        return l.context >= .9*l.limit ? 2 : int(l.context >= .8*l.limit);
      };
      if (warningLevel(uiLedger) != warningLevel(snap.ledger)) Lstrip.dirty = true;
      uiLedger = snap.ledger;
      uiDataVersion = snap.dataVersion;
      if (sessionSwitched) {
        Lstrip.dirty = true;
        historyOffset = 0;
        expanded = false;
      }
    }
    auto previous = summary;
    formatSummary();
    if (previous != summary || langChanged) {
      SetWindowTextW(strip, summary.c_str());
      Lstrip.dirty = true;
    }
    Lpanel.dirty = true;
  }

  if (snap.target != fg || !snap.hasGeometry || uiActive.empty()) {
    hide();
    return;
  }

  RECT client{};
  if (!GetClientRect(fg, &client)) {
    hide();
    return;
  }
  MapWindowPoints(fg, nullptr, reinterpret_cast<POINT *>(&client), 2);

  RECT r{client.left + snap.relBounds.left, client.top + snap.relBounds.top,
         client.left + snap.relBounds.right,
         client.top + snap.relBounds.bottom};

  int dpi = GetDpiForWindow(fg);
  currentDpi = dpi > 0 ? dpi : 96;
  auto dip = [dpi = currentDpi](int n) { return MulDiv(n, dpi, 96); };
  int width = r.right - r.left;
  if (width < dip(60) || r.bottom < client.top ||
      r.bottom > client.bottom || r.left < client.left ||
      r.right > client.right) {
    hide();
    return;
  }
  RECT gap = snap.relGap;
  OffsetRect(&gap,client.left,client.top);
  auto next = layoutBar(client,r,snap.hasGap,gap,currentDpi);
  if (!next.ok) { hide(); return; }
  if(next.visible != barLayout.visible) Lstrip.dirty=true;
  barLayout=std::move(next);
  auto placeRect=[](HWND w, RECT rc){place(w,rc.left,rc.top,rc.right-rc.left,rc.bottom-rc.top);};

  POINT cursor{};
  GetCursorPos(&cursor);
  HWND hovered = WindowFromPoint(cursor);
  if (hovered==strip || hovered==panel) lastHoverTick=now;
  if (hovered==strip && now>=previewDelay) preview=true;
  if (hovered!=strip && hovered!=panel && now-lastHoverTick>=600) preview=false;
  static bool lastOpen=false;
  if(lastOpen!=(expanded || preview)) Lstrip.dirty=Lpanel.dirty=true;
  lastOpen=expanded || preview;
  placeRect(strip,barLayout.strip);

  if (expanded || preview) {
    bool waiting = uiActive.empty() || !uiLedger.seen;
    auto pl=layoutPanel(client,r,barLayout.strip,currentDpi,int(uiLedger.turns.size()),waiting);
    if(pl.ok){
      if(pl.rows!=panelRows || pl.kpi!=panelKpi) Lpanel.dirty=true;
      panelRows=pl.rows; panelKpi=pl.kpi; panelCardW=pl.cardW; panelCardH=pl.cardH;
      historyOffset=std::clamp(historyOffset,0,std::max(0,int(uiLedger.turns.size())-panelRows));
      if(!IsWindowVisible(panel)){fadeStart=now;SetTimer(strip,fadeTimer,15,nullptr);}
      placeRect(panel,pl.window);
    }else ShowWindow(panel,SW_HIDE);
  } else {
    ShowWindow(panel, SW_HIDE);
  }
}

void save() {
  std::lock_guard lock(stateMutex);
  pendingPrefs = Prefs{alpha, hidden, themeMode, langMode};
  workerDirty = true;
  workerCv.notify_one();
}

std::wstring grouped(int64_t n) {
  auto s = std::to_wstring(n);
  for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), L",");
  return s;
}

void renderPanel(ID2D1RenderTarget *rt, float, float) {
  using namespace gfx;
  auto p = palette(lightTheme);
  const float m = 10, dpi = float(currentDpi);
  D2D1_RECT_F card{m, m, m + panelCardW, m + panelCardH};
  shadow(rt, card, 12, p);
  fillRound(rt, card, 12, p.surface);
  strokeRound(rt, card, 12, p.line, dpi);

  float L = card.left + 14, R = card.right - 14, y = card.top + 12;
  const auto &l = uiLedger;
  const Turn *t = l.turns.empty() ? nullptr : &l.turns.back();

  // 1. header
  text(rt, T(L"Token 用量", L"Token Usage"), fTitle.Get(), L, y, 160, 22, p.text);
  float rx = R;
  std::wstring pin = expanded ? T(L"已固定", L"Pinned") : T(L"预览", L"Preview");
  float pw = measure(pin, fSmall.Get());
  text(rt, pin, fSmall.Get(), rx - pw, y, pw, 22, p.text3);
  rx -= pw + 8;
  if (t) {
    bool live = !t->done;
    std::wstring chip = live ? T(L"进行中", L"Live") : T(L"已完成", L"Done");
    float cw = measure(chip, fSmall.Get()) + 16 + (live ? 8 : 0);
    D2D1_RECT_F c{rx - cw, y + 2, rx, y + 20};
    fillRound(rt, c, 9, live ? p.accentSoft : p.subtle);
    float tx = c.left + 8;
    if (live) { dot(rt, tx + 2, y + 11, 4, p.accent); tx += 8; }
    text(rt, chip, fSmall.Get(), tx, y + 2, cw, 18, live ? p.accent : p.text3);
  }
  y += 22 + 10;

  if (uiActive.empty() || !l.seen) {
    bool noSession = uiActive.empty();
    text(rt, noSession ? T(L"等待识别会话", L"Waiting for session")
                       : T(L"等待用量快照", L"Waiting for usage"),
         fBody.Get(), L, y, R - L, 20, p.text);
    text(rt, noSession ? T(L"切换到目标 Codex 对话后自动读取。",
                           L"Switch to a Codex thread to load usage.")
                       : T(L"当前会话尚无可用的 Token 用量。",
                           L"No token usage snapshot available yet."),
         fSmall.Get(), L, y + 20, R - L, 18, p.text2);
    return;
  }

  // 2. KPI tiles
  if (panelKpi) {
    float tw = (R - L - 16) / 3;
    auto tile = [&](int i, const std::wstring &label, const std::wstring &value,
                    D2D1_COLOR_F vc, const std::wstring &unit,
                    const std::wstring &sub, bool withBar) {
      float x = L + i * (tw + 8);
      fillRound(rt, {x, y, x + tw, y + 71}, 8, p.subtle);
      text(rt, label, fSmall.Get(), x + 9, y + 6, tw - 18, 14, p.text2);
      float vw = text(rt, value, fKpi.Get(), x + 9, y + 20, tw - 18, 24, vc);
      if (!unit.empty())
        text(rt, unit, fSmall.Get(), x + 9 + vw, y + 27, tw - 18 - vw, 15, p.text2);
      if (withBar) bar(rt, x + 9, y + 46, tw - 18, 4, ctxRatio, p.track, levelColor(p, ctxRatio));
      text(rt, sub, fSmall.Get(), x + 9, y + 51, tw - 18, 14, p.text3, Align::Left, true);
    };
    tile(0, T(L"会话累计", L"Session Total"), number(l.cumulative.total), p.text, L"", grouped(l.cumulative.total), false);
    if (l.limit > 0)
      tile(1, T(L"上下文", L"Context"), percent(l.context, l.limit),
           ctxRatio >= .8 ? levelColor(p, ctxRatio) : p.text, L"",
           number(l.context) + L" / " + number(l.limit), true);
    else
      tile(1, T(L"上下文", L"Context"), number(l.context), p.text, L"", T(L"上限未知", L"Unknown limit"), false);
    bool sp = t && t->speed > 0;
    tile(2, T(L"上段输出", L"Last Output"), sp ? std::to_wstring(std::llround(t->speed)) : L"—", p.text,
         L" tok/s", T(L"已完成的可见消息", L"Completed message"), false);
    y += 71 + 10;
  }

  // 3. table header
  float x0 = L + 6, x4 = R - 6, rest = x4 - (x0 + 40);
  float x1 = x0 + 40, x2 = x1 + rest * .26f, x3 = x2 + rest * .22f;
  text(rt, T(L"轮次", L"Turn"), fSmall.Get(), x0, y, 40, 18, p.text3);
  text(rt, T(L"输入", L"Input"), fSmall.Get(), x1, y, x2 - x1, 18, p.text3, Align::Right);
  text(rt, T(L"输出", L"Output"), fSmall.Get(), x2, y, x3 - x2, 18, p.text3, Align::Right);
  text(rt, T(L"缓存命中", L"Cache Hit"), fSmall.Get(), x3, y, x4 - x3, 18, p.text3, Align::Right);
  y += 18;
  float trackTop = y;

  // 4. rows (newest first)
  int n = int(l.turns.size());
  int end = std::max(0, n - historyOffset);
  for (int i = end - 1, k = 0; i >= 0 && k < panelRows; --i, ++k) {
    const auto &row = l.turns[size_t(i)];
    bool latest = i == n - 1;
    if (latest) {
      fillRound(rt, {L, y, R, y + 22}, 6, p.subtle);
      fillRound(rt, {L, y + 4, L + 2, y + 18}, 1, p.accent);
    }
    text(rt, L"#" + std::to_wstring(i + 1), fBody.Get(), x0, y, 40, 22,
         latest ? p.accent : p.text2);
    if (row.known && row.counted) {
      text(rt, number(row.usage.in), fBody.Get(), x1, y, x2 - x1, 22, p.text, Align::Right);
      text(rt, number(row.usage.out), fBody.Get(), x2, y, x3 - x2, 22, p.text, Align::Right);
      double hit = row.usage.in > 0 ? double(row.usage.cache) / row.usage.in : 0;
      text(rt, percent(row.usage.cache, row.usage.in), fBody.Get(), x4 - 34, y, 34, 22,
           p.text2, Align::Right);
      bar(rt, x4 - 34 - 6 - 34, y + 9, 34, 4, hit, p.track,
          {p.accent.r, p.accent.g, p.accent.b, .75f});
      text(rt, number(row.usage.cache), fBody.Get(), x3, y, (x4 - 34 - 6 - 34 - 8) - x3, 22,
           p.text, Align::Right);
    } else {
      text(rt, T(L"数据不全", L"Incomplete"), fBody.Get(), x1, y, x4 - x1, 22, p.text3, Align::Right);
    }
    y += 22;
  }

  // 5. scroll indicator
  if (n > panelRows) {
    float trackH = y - trackTop;
    float th = std::max(12.f, trackH * panelRows / n);
    float ty = trackTop + (trackH - th) * historyOffset / std::max(1, n - panelRows);
    fillRound(rt, {card.right - 5 - 3, ty, card.right - 5, ty + th}, 1.5f,
              {p.text3.r, p.text3.g, p.text3.b, .45f});
  }

  // 6. footer
  y += 6;
  hline(rt, L, R, y, p.line, dpi);
  y += 1 + 6;
  int last = end, first = last > 0 ? std::max(1, end - panelRows + 1) : 0;
  std::wstring left = last > 0
                          ? (zhUI ? L"第 " + std::to_wstring(first) + L"–" +
                                        std::to_wstring(last) + L" 轮 / 共 " +
                                        std::to_wstring(n) + L" 轮"
                                  : L"Turns " + std::to_wstring(first) + L"–" +
                                        std::to_wstring(last) + L" of " +
                                        std::to_wstring(n))
                          : std::wstring(T(L"共 0 轮", L"0 turns"));
  std::wstring right = T(L"滚轮翻页 · 右击状态条设置", L"Scroll to page · Right-click strip");
  float lw = text(rt, left, fSmall.Get(), L, y, R - L, 14, p.text3);
  if (lw + 16 + measure(right, fSmall.Get()) <= R - L)
    text(rt, right, fSmall.Get(), L, y, R - L, 14, p.text3, Align::Right);
}

void drawLayer(HWND w,ID2D1RenderTarget* rt,float width,float height){
  if(w==strip) renderStrip(rt,width,height);
  else renderPanel(rt,width,height);
}

void showMenu(HWND w) {
  HMENU menu = CreatePopupMenu(), op = CreatePopupMenu(),
        th = CreatePopupMenu(), lg = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, 1,
              hidden ? T(L"显示用量", L"Show meter")
                     : T(L"隐藏用量", L"Hide meter"));
  const wchar_t *opNames[] = {L"100%", L"90%", L"80%", L"70%"};
  int opSel = 0;
  for (int i = 0; i < 4; ++i) {
    AppendMenuW(op, MF_STRING, 10 + i, opNames[i]);
    if (std::abs(alpha - kAlphas[i]) < std::abs(alpha - kAlphas[opSel])) opSel = i;
  }
  CheckMenuRadioItem(op, 10, 13, 10 + opSel, MF_BYCOMMAND);
  const wchar_t *thNames[] = {
      T(L"跟随 Codex", L"Follow Codex"), T(L"跟随系统", L"Follow System"),
      T(L"浅色", L"Light"), T(L"深色", L"Dark")};
  for (int i = 0; i < 4; ++i) AppendMenuW(th, MF_STRING, 20 + i, thNames[i]);
  CheckMenuRadioItem(th, 20, 23, 20 + themeMode, MF_BYCOMMAND);
  const wchar_t *lgNames[] = {
      T(L"跟随 Codex", L"Follow Codex"), T(L"跟随系统", L"Follow System"),
      L"中文", L"English"};
  for (int i = 0; i < 4; ++i) AppendMenuW(lg, MF_STRING, 30 + i, lgNames[i]);
  CheckMenuRadioItem(lg, 30, 33, 30 + langMode, MF_BYCOMMAND);
  AppendMenuW(menu, MF_POPUP, UINT_PTR(op), T(L"不透明度", L"Opacity"));
  AppendMenuW(menu, MF_POPUP, UINT_PTR(th), T(L"主题", L"Theme"));
  AppendMenuW(menu, MF_POPUP, UINT_PTR(lg), T(L"语言", L"Language"));
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, 3, T(L"退出状态条", L"Exit meter"));

  POINT pt; GetCursorPos(&pt);
  menuOpen = true;
  SetForegroundWindow(w);                       // required by TrackPopupMenu
  int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, w, nullptr);
  PostMessageW(w, WM_NULL, 0, 0);
  DestroyMenu(menu);                            // destroys submenus too
  menuOpen = false;
  if (owner && IsWindow(owner)) SetForegroundWindow(owner);

  if (choice == 1) { hidden = !hidden; Lstrip.dirty = true; }
  if (choice >= 10 && choice <= 13) { alpha = kAlphas[choice - 10]; }
  if (choice >= 20 && choice <= 23) { themeMode = choice - 20; }
  if (choice >= 30 && choice <= 33) { langMode = choice - 30; }
  if (choice == 3) PostQuitMessage(0);
  if (choice && choice!=3) save();
  refresh();
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case prefsMessage: {
    alpha = int(wp);
    bool nextHidden = (lp & 1) != 0;
    if (nextHidden != hidden) Lstrip.dirty = true;
    hidden = nextHidden;
    themeMode = std::clamp(int((lp >> 1) & 3), 0, 3);
    langMode = std::clamp(int((lp >> 3) & 3), 0, 3);
    refresh();
    return 0;
  }
  case moveMessage:
    moveQueued = false;
    {
      std::lock_guard lock(stateMutex);
      workerDirty = true;
      workerCv.notify_one();
    }
    refresh();
    return 0;
  case snapshotMessage:
    refresh();
    return 0;
  case WM_SETTINGCHANGE:
    systemLight = queryLightTheme();
    systemZh = querySystemZh();
    refresh();
    return 0;
  case WM_MOUSEACTIVATE:
    return MA_NOACTIVATE;
  case WM_MOUSEMOVE:
    if (w == strip) {
      auto now = GetTickCount64();
      lastHoverTick = now;
      bool needRefresh = false;
      if (!stripHover) {
        stripHover = true;
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, w, 0};
        TrackMouseEvent(&track);
        Lstrip.dirty = true;
        needRefresh = true;
      }
      if (!preview && now >= previewDelay) {
        preview = true;
        needRefresh = true;
      }
      if (needRefresh) refresh();
    }
    return 0;
  case WM_MOUSELEAVE:
    if (w == strip) {
      stripHover = false;
      Lstrip.dirty = true;
      refresh();
    }
    return 0;
  case WM_TIMER:
    if(wp==fadeTimer){
      BYTE a=panelAlpha();
      if(IsWindowVisible(panel) && Lpanel.opacity!=a && Lpanel.surface.present(panel,Lpanel.x,Lpanel.y,a)) Lpanel.opacity=a;
      if(a==255 || !IsWindowVisible(panel)){KillTimer(strip,fadeTimer);fadeStart=0;}
      return 0;
    }
    refresh();
    return 0;
  case WM_LBUTTONUP:
    if (w == strip) {
      expanded = !expanded;
      Lpanel.dirty = true;
      Lstrip.dirty = true;
      preview = false;
      previewDelay = GetTickCount64() + 1000;
      refresh();
    }
    return 0;
  case WM_MOUSEWHEEL:
    if (w == panel || (w == strip && (expanded || preview))) {
      int maximum = std::max(0, int(uiLedger.turns.size()) - panelRows);
      int nextOffset =
          std::clamp(historyOffset + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1),
                     0, maximum);
      if (nextOffset == historyOffset) return 0;
      historyOffset = nextOffset;
      Lpanel.dirty = true;
      refresh();
    }
    return 0;
  case WM_RBUTTONUP:
    if (w == strip) showMenu(w);
    return 0;
  case WM_PAINT:
    ValidateRect(w, nullptr);
    return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

constexpr wchar_t kMeterMutex[] = L"Local\\DoplarsCodexComposerMeterV1";
constexpr wchar_t kWatchMutex[] = L"Local\\DoplarsCodexComposerMeterWatchV1";
constexpr wchar_t kWatchClass[] = L"CodexComposerMeterWatch";
ULONGLONG lastWatchLaunch{};

void launchAttachedMeter() {
  ULONGLONG now = GetTickCount64();
  if (lastWatchLaunch && now - lastWatchLaunch < 1500) return;
  if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kMeterMutex)) {
    CloseHandle(m);
    return;
  }
  wchar_t exe[MAX_PATH]{};
  DWORD len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!len || len >= MAX_PATH) return;
  std::wstring cmd = std::wstring(L"\"") + exe + L"\" --attach";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE,
                     CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    lastWatchLaunch = now;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

void CALLBACK watchForeground(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject,
                              LONG, DWORD, DWORD) {
  if (idObject == OBJID_WINDOW && hwnd && officialWindow(hwnd, false))
    launchAttachedMeter();
}

LRESULT CALLBACK watchProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_CLOSE || msg == WM_ENDSESSION) {
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

int runWatch(HINSTANCE inst) {
  HANDLE lock = CreateMutexW(nullptr, FALSE, kWatchMutex);
  if (!lock || GetLastError() == ERROR_ALREADY_EXISTS) {
    if (lock) CloseHandle(lock);
    return 0;
  }
  WNDCLASSW wc{};
  wc.lpfnWndProc = watchProc;
  wc.hInstance = inst;
  wc.lpszClassName = kWatchClass;
  RegisterClassW(&wc);
  HWND msgWnd = CreateWindowExW(0, kWatchClass, L"", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, inst, nullptr);
  HWINEVENTHOOK hook = SetWinEventHook(
      EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
      watchForeground, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  if (!hosts().empty())
    launchAttachedMeter();
  SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1));
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  if (hook) UnhookWinEvent(hook);
  if (msgWnd) DestroyWindow(msgWnd);
  CloseHandle(lock);
  return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
  int argc{};
  auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc == 2 && std::wstring(argv[1]) == L"--watch") {
    LocalFree(argv);
    return runWatch(inst);
  }
  if (argc == 2 && std::wstring(argv[1]) == L"--unwatch") {
    LocalFree(argv);
    if (HWND w = FindWindowExW(HWND_MESSAGE, nullptr, kWatchClass, nullptr))
      PostMessageW(w, WM_CLOSE, 0, 0);
    return 0;
  }
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (argc == 4 && std::wstring(argv[1]) == L"--inspect") {
    Tail t;
    t.path = argv[2];
    t.update();
    Json report = {{"turns", t.ledger.turns.size()},
                   {"total", t.ledger.cumulative.total},
                   {"context", t.ledger.context},
                   {"window", t.ledger.limit},
                   {"offset", t.offset}};
    if (!t.ledger.turns.empty()) {
      const auto &last = t.ledger.turns.back();
      report["last"] = {{"input", last.usage.in},    {"output", last.usage.out},
                        {"cache", last.usage.cache}, {"speed", last.speed},
                        {"complete", last.done},     {"known", last.known}};
    }
    std::ofstream(fs::path(argv[3])) << report;
    LocalFree(argv);
    CoUninitialize();
    return t.ledger.seen ? 0 : 1;
  }
  if (argc == 3 && std::wstring(argv[1]) == L"--probe") {
    bool found = false;
    {
      Geometry geo;
      Titles titles;
      auto list = hosts();
      for (int i = 0; i < 4 && !found; ++i) {
        for (auto w : list)
          if (geo.update(w)) {
            found = true;
            break;
          }
        if (!found)
          Sleep(1200);
      }
      RECT gap{};
      bool hasGap = found && geo.toolbarGap(gap, GetDpiForWindow(geo.window));
      int theme = found ? sampleHostTheme(geo.window, geo.bounds) : -1;
      auto selected = titles.resolve(geo.title());
      Tail sample;
      if (!selected.empty()) {
        sample.path = locate(selected);
        sample.update();
      }
      std::ofstream(fs::path(argv[2]))
          << Json{{"windows", list.size()},
                  {"composer", found},
                  {"gap", hasGap ? Json::array({gap.left,gap.top,gap.right,gap.bottom}) : Json(nullptr)},
                  {"hostTheme", theme < 0 ? -1 : theme},
                  {"hostLang", geo.detectedLang},
                  {"session", selected},
                  {"usage", sample.ledger.seen},
                  {"width", geo.bounds.right - geo.bounds.left},
                  {"height", geo.bounds.bottom - geo.bounds.top}};
    }
    LocalFree(argv);
    CoUninitialize();
    return found ? 0 : 1;
  }
  bool attach = argc > 1 && std::wstring(argv[1]) == L"--attach";
  LocalFree(argv);
  if (!attach)
    ShellExecuteW(nullptr, L"open", L"explorer.exe",
                  L"shell:AppsFolder\\OpenAI.Codex_2p2nqsd0c76g0!App", nullptr,
                  SW_SHOWNORMAL);
  HANDLE singleton =
      CreateMutexW(nullptr, FALSE, kMeterMutex);
  if (!singleton || GetLastError() == ERROR_ALREADY_EXISTS) {
    CoUninitialize();
    return 0;
  }
  lightTheme = systemLight = queryLightTheme();
  zhUI = systemZh = querySystemZh();
  WNDCLASSW wc{};
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = proc;
  wc.hInstance = inst;
  wc.lpszClassName = L"CodexComposerMeter";
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!gfx::init()) {
    gfx::shutdown(); CloseHandle(singleton); CoUninitialize(); return 1;
  }
  RegisterClassW(&wc);
  auto make = [&]() {
    auto w =
        CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
                            WS_EX_NOACTIVATE,
                        wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                        nullptr, inst, nullptr);
    return w;
  };
  formatSummary();
  strip = make();
  SetWindowTextW(strip,summary.c_str());
  panel = make();


  std::thread([] { binding->monitor(); }).detach();
  std::thread worker(workerLoop);

  born = GetTickCount64();
  SetTimer(strip, timerId, 180, nullptr);
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  stopWorker.store(true);
  workerCv.notify_all();
  if (worker.joinable())
    worker.join();
  if (motionHook)
    UnhookWinEvent(motionHook);
  KillTimer(strip, timerId);
  for (HWND w : {panel, strip})
    DestroyWindow(w);
  for (Layer *l : {&Lstrip, &Lpanel}) l->surface.release();

  gfx::shutdown();
  if (hostProcess)
    CloseHandle(hostProcess);
  CloseHandle(singleton);
  CoUninitialize();
  return 0;
}
