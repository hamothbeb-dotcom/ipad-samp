// ipadcef.asi - Browser Chromium (CEF) di dalam GTA SA / SA-MP
//
// Cara kerja singkat:
//  1. Thread kecil menunggu device Direct3D9 milik game, lalu mem-patch vtable
//     (EndScene + Present) milik device itu.
//  2. Saat pertama kali ada perintah ipad_open(), CEF diinisialisasi (off-screen).
//  3. Tiap frame: CefDoMessageLoopWork(), upload hasil render CEF ke tekstur D3D9,
//     lalu gambar "iPad" (bezel + tekstur) di atas layar game.
//  4. Window game di-subclass supaya mouse/keyboard diteruskan ke browser
//     selama iPad terlihat.
//  5. Fungsi export (ipad_*) dipanggil dari Lua (MoonLoader) lewat ffi.

#include <windows.h>
#include <d3d9.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_command_line.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_render_handler.h"

// ---------------------------------------------------------------------------
// State global
// ---------------------------------------------------------------------------
static HMODULE g_module = nullptr;
static std::wstring g_dir;  // <folder GTA>\ipadcef
static std::mutex g_mtx;

static std::atomic<bool> g_visible{false};
static std::atomic<int> g_rx{100}, g_ry{100}, g_rw{800}, g_rh{600};
static std::atomic<int> g_navAction{-1};  // 0 back, 1 forward, 2 reload
static std::atomic<int> g_muteReq{-1};
static std::atomic<int> g_poll{0};        // 1 = ESC, 2 = F1 (home)
static std::atomic<int> g_status{0};      // 0 idle, 1 CEF siap, 2 gagal, 3 browser jadi

static std::string g_pendingUrl;
static bool g_hasPendingUrl = false;

static bool g_cefInit = false;
static bool g_creating = false;
static int g_mainId = 0;
static HWND g_hwnd = nullptr;
static bool g_frameDone = false;
static bool g_down[3] = {false, false, false};  // left, middle, right

static std::vector<uint8_t> g_pix;
static int g_pw = 0, g_ph = 0;
static bool g_dirty = false;
static IDirect3DTexture9* g_tex = nullptr;
static int g_tw = 0, g_th = 0;

static const int kBezel = 14;

// Objek CEF sengaja "bocor" (tidak pernah di-destruct) supaya tidak crash
// saat proses game ditutup.
template <class T>
static CefRefPtr<T>& Leak() {
  static CefRefPtr<T>* p = new CefRefPtr<T>();
  return *p;
}

static void Log(const char* fmt, ...) {
  std::wstring path = g_dir + L"\\asi.log";
  FILE* f = _wfopen(path.c_str(), L"a");
  if (!f) return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fputc('\n', f);
  fclose(f);
}

// ---------------------------------------------------------------------------
// CEF: App + Client
// ---------------------------------------------------------------------------
class App : public CefApp {
 public:
  void OnBeforeCommandLineProcessing(const CefString& process_type,
                                     CefRefPtr<CefCommandLine> cl) override {
    cl->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
    cl->AppendSwitch("disable-gpu");
    cl->AppendSwitch("disable-gpu-compositing");
  }
  IMPLEMENT_REFCOUNTING(App);
};

class Client : public CefClient, public CefRenderHandler, public CefLifeSpanHandler {
 public:
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }

  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
    int w = g_rw.load(), h = g_rh.load();
    rect = CefRect(0, 0, w > 0 ? w : 1, h > 0 ? h : 1);
  }

  void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList&,
               const void* buffer, int w, int h) override {
    if (type != PET_VIEW) return;
    if (g_mainId != 0 && browser->GetIdentifier() != g_mainId) return;
    const uint8_t* src = static_cast<const uint8_t*>(buffer);
    g_pix.assign(src, src + static_cast<size_t>(w) * h * 4);
    g_pw = w;
    g_ph = h;
    g_dirty = true;
  }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    if (!Leak<CefBrowser>()) {
      Leak<CefBrowser>() = browser;
      g_mainId = browser->GetIdentifier();
      g_status = 3;
      Log("Browser dibuat (id %d).", g_mainId);
    }
  }

  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    if (g_mainId == browser->GetIdentifier()) {
      Leak<CefBrowser>() = nullptr;
      g_mainId = 0;
      g_creating = false;
    }
  }

  IMPLEMENT_REFCOUNTING(Client);
};

static bool CefDllPresent() {
  std::wstring dll = g_dir + L"\\libcef.dll";
  return GetFileAttributesW(dll.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool InitCefImpl() {
  CefMainArgs args(GetModuleHandleW(nullptr));
  CefSettings s;
  s.no_sandbox = true;
  s.windowless_rendering_enabled = true;
  s.multi_threaded_message_loop = false;
  s.log_severity = LOGSEVERITY_WARNING;
  CefString(&s.browser_subprocess_path) = g_dir + L"\\ipadcef_helper.exe";
  CefString(&s.resources_dir_path) = g_dir;
  CefString(&s.locales_dir_path) = g_dir + L"\\locales";
  CefString(&s.root_cache_path) = g_dir + L"\\cache";
  CefString(&s.cache_path) = g_dir + L"\\cache";
  CefString(&s.log_file) = g_dir + L"\\cef.log";
  CefString(&s.locale) = "en-US";
  Leak<App>() = new App();
  return CefInitialize(args, s, Leak<App>(), nullptr);
}

// Fungsi terpisah tanpa objek C++ supaya boleh pakai __try.
static bool TryInit() {
  __try {
    return InitCefImpl();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

static void CreateBrowserNow(const std::string& url) {
  CefWindowInfo wi;
  wi.SetAsWindowless(g_hwnd);
  CefBrowserSettings bs;
  bs.windowless_frame_rate = 60;
  if (!Leak<Client>()) Leak<Client>() = new Client();
  CefBrowserHost::CreateBrowser(wi, Leak<Client>(), CefString(url), bs, nullptr, nullptr);
  Log("CreateBrowser: %s", url.c_str());
}

// ---------------------------------------------------------------------------
// Input: subclass window game
// ---------------------------------------------------------------------------
static WNDPROC g_origProc = nullptr;
static bool g_wndUnicode = false;

static bool Inside(int x, int y) {
  return x >= g_rx && y >= g_ry && x < g_rx + g_rw && y < g_ry + g_rh;
}

static uint32_t KeyMods(WPARAM w) {
  uint32_t m = 0;
  if (GetKeyState(VK_SHIFT) & 0x8000) m |= EVENTFLAG_SHIFT_DOWN;
  if (GetKeyState(VK_CONTROL) & 0x8000) m |= EVENTFLAG_CONTROL_DOWN;
  if (GetKeyState(VK_MENU) & 0x8000) m |= EVENTFLAG_ALT_DOWN;
  if (w & MK_LBUTTON) m |= EVENTFLAG_LEFT_MOUSE_BUTTON;
  if (w & MK_MBUTTON) m |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
  if (w & MK_RBUTTON) m |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
  return m;
}

static CefMouseEvent MakeMouse(int x, int y, WPARAM w) {
  CefMouseEvent e;
  e.x = x - g_rx;
  e.y = y - g_ry;
  e.modifiers = KeyMods(w);
  return e;
}

static LRESULT CallOrig(HWND h, UINT m, WPARAM w, LPARAM l) {
  return g_wndUnicode ? CallWindowProcW(g_origProc, h, m, w, l)
                      : CallWindowProcA(g_origProc, h, m, w, l);
}

static LRESULT CALLBACK HookedWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  CefRefPtr<CefBrowser>& br = Leak<CefBrowser>();
  if (g_visible.load() && br) {
    CefRefPtr<CefBrowserHost> host = br->GetHost();
    static const cef_mouse_button_type_t kBtn[3] = {MBT_LEFT, MBT_MIDDLE, MBT_RIGHT};

    switch (m) {
      case WM_MOUSEMOVE: {
        int x = (short)LOWORD(l), y = (short)HIWORD(l);
        bool inside = Inside(x, y);
        if (inside || g_down[0] || g_down[1] || g_down[2])
          host->SendMouseMoveEvent(MakeMouse(x, y, w), false);
        if (inside) return 0;
        break;
      }
      case WM_LBUTTONDOWN:
      case WM_MBUTTONDOWN:
      case WM_RBUTTONDOWN: {
        int x = (short)LOWORD(l), y = (short)HIWORD(l);
        if (!Inside(x, y)) break;
        int i = (m == WM_LBUTTONDOWN) ? 0 : (m == WM_MBUTTONDOWN ? 1 : 2);
        g_down[i] = true;
        host->SendFocusEvent(true);
        host->SendMouseClickEvent(MakeMouse(x, y, w), kBtn[i], false, 1);
        return 0;
      }
      case WM_LBUTTONUP:
      case WM_MBUTTONUP:
      case WM_RBUTTONUP: {
        int i = (m == WM_LBUTTONUP) ? 0 : (m == WM_MBUTTONUP ? 1 : 2);
        if (!g_down[i]) break;
        g_down[i] = false;
        int x = (short)LOWORD(l), y = (short)HIWORD(l);
        host->SendMouseClickEvent(MakeMouse(x, y, w), kBtn[i], true, 1);
        return 0;
      }
      case WM_MOUSEWHEEL: {
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        ScreenToClient(h, &pt);
        if (!Inside(pt.x, pt.y)) break;
        host->SendMouseWheelEvent(MakeMouse(pt.x, pt.y, LOWORD(w)), 0,
                                  (short)HIWORD(w));
        return 0;
      }
      case WM_KEYDOWN:
      case WM_KEYUP: {
        bool down = (m == WM_KEYDOWN);
        bool repeat = (l & (1 << 30)) != 0;
        if (w == VK_ESCAPE) {
          if (down && !repeat) g_poll = 1;
          return 0;
        }
        if (w == VK_F1) {
          if (down && !repeat) g_poll = 2;
          return 0;
        }
        if (w == VK_F5) {
          if (down && !repeat) br->Reload();
          return 0;
        }
        CefKeyEvent ke;
        ke.type = down ? KEYEVENT_RAWKEYDOWN : KEYEVENT_KEYUP;
        ke.windows_key_code = (int)w;
        ke.native_key_code = (int)l;
        ke.modifiers = KeyMods(0);
        host->SendKeyEvent(ke);
        return 0;
      }
      case WM_CHAR: {
        wchar_t ch = (wchar_t)w;
        if (!g_wndUnicode) {
          char c = (char)w;
          MultiByteToWideChar(CP_ACP, 0, &c, 1, &ch, 1);
        }
        CefKeyEvent ke;
        ke.type = KEYEVENT_CHAR;
        ke.windows_key_code = (int)ch;
        ke.character = ch;
        ke.unmodified_character = ch;
        ke.native_key_code = (int)l;
        ke.modifiers = KeyMods(0);
        host->SendKeyEvent(ke);
        return 0;
      }
      case WM_SYSKEYDOWN: {
        if (w == VK_LEFT) { br->GoBack(); return 0; }
        if (w == VK_RIGHT) { br->GoForward(); return 0; }
        break;
      }
      default:
        break;
    }
  }
  return CallOrig(h, m, w, l);
}

static void InstallWndProc(HWND hwnd) {
  if (g_origProc || !hwnd) return;
  g_hwnd = hwnd;
  g_wndUnicode = IsWindowUnicode(hwnd) != FALSE;
  g_origProc = (WNDPROC)(g_wndUnicode
                             ? SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)HookedWndProc)
                             : SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)HookedWndProc));
  Log("Window di-subclass (unicode=%d).", (int)g_wndUnicode);
}

// ---------------------------------------------------------------------------
// Render: upload tekstur + gambar iPad
// ---------------------------------------------------------------------------
struct Vtx {
  float x, y, z, rhw;
  DWORD color;
  float u, v;
};
static const DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

static void Quad(IDirect3DDevice9* d, float x, float y, float w, float h, DWORD c) {
  Vtx v[4] = {
      {x - 0.5f, y - 0.5f, 0.f, 1.f, c, 0.f, 0.f},
      {x + w - 0.5f, y - 0.5f, 0.f, 1.f, c, 1.f, 0.f},
      {x - 0.5f, y + h - 0.5f, 0.f, 1.f, c, 0.f, 1.f},
      {x + w - 0.5f, y + h - 0.5f, 0.f, 1.f, c, 1.f, 1.f},
  };
  d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vtx));
}

static void UploadTexture(IDirect3DDevice9* d) {
  if (!g_dirty || g_pw <= 0 || g_ph <= 0) return;
  if (!g_tex || g_tw != g_pw || g_th != g_ph) {
    if (g_tex) {
      g_tex->Release();
      g_tex = nullptr;
    }
    if (FAILED(d->CreateTexture(g_pw, g_ph, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tex,
                                nullptr))) {
      g_tex = nullptr;
      Log("CreateTexture gagal (%dx%d).", g_pw, g_ph);
      return;
    }
    g_tw = g_pw;
    g_th = g_ph;
  }
  D3DLOCKED_RECT lr;
  if (SUCCEEDED(g_tex->LockRect(0, &lr, nullptr, 0))) {
    for (int y = 0; y < g_ph; ++y)
      memcpy(static_cast<uint8_t*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch,
             &g_pix[static_cast<size_t>(y) * g_pw * 4], static_cast<size_t>(g_pw) * 4);
    g_tex->UnlockRect(0);
  }
  g_dirty = false;
}

static void DrawPad(IDirect3DDevice9* d) {
  UploadTexture(d);

  IDirect3DStateBlock9* sb = nullptr;
  if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
  sb->Capture();

  d->SetPixelShader(nullptr);
  d->SetVertexShader(nullptr);
  d->SetFVF(kFvf);
  d->SetRenderState(D3DRS_ZENABLE, FALSE);
  d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  d->SetRenderState(D3DRS_LIGHTING, FALSE);
  d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  d->SetRenderState(D3DRS_FOGENABLE, FALSE);
  d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
  d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
  d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
  d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
  d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
  d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
  d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

  const float x = (float)g_rx.load(), y = (float)g_ry.load();
  const float w = (float)g_rw.load(), h = (float)g_rh.load();

  // bezel + layar kosong
  d->SetTexture(0, nullptr);
  d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
  d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
  Quad(d, x - kBezel, y - kBezel, w + 2 * kBezel, h + 2 * kBezel, 0xFF141418);
  Quad(d, x, y, w, h, 0xFF202026);

  // hasil render browser
  if (g_tex) {
    d->SetTexture(0, g_tex);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    Quad(d, x, y, w, h, 0xFFFFFFFF);
  }

  sb->Apply();
  sb->Release();
}

static bool IsBackbufferTarget(IDirect3DDevice9* d) {
  IDirect3DSurface9 *rt = nullptr, *bb = nullptr;
  bool same = false;
  if (SUCCEEDED(d->GetRenderTarget(0, &rt)) && rt &&
      SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
    D3DSURFACE_DESC a, b;
    if (SUCCEEDED(rt->GetDesc(&a)) && SUCCEEDED(bb->GetDesc(&b)))
      same = (a.Width == b.Width && a.Height == b.Height);
  }
  if (rt) rt->Release();
  if (bb) bb->Release();
  return same;
}

// ---------------------------------------------------------------------------
// Per-frame
// ---------------------------------------------------------------------------
static void ProcessCommands() {
  std::string url;
  bool has = false;
  {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_hasPendingUrl) {
      url = g_pendingUrl;
      has = true;
    }
  }

  CefRefPtr<CefBrowser>& br = Leak<CefBrowser>();

  if (has) {
    bool consumed = true;
    if (!g_cefInit && g_status.load() != 2) {
      if (CefDllPresent() && TryInit()) {
        g_cefInit = true;
        g_status = 1;
        Log("CEF siap.");
      } else {
        g_status = 2;
        Log("CEF gagal di-init (cek libcef.dll di folder ipadcef dan cef.log).");
      }
    }
    if (g_cefInit) {
      if (br) {
        br->GetMainFrame()->LoadURL(url);
      } else if (!g_creating) {
        CreateBrowserNow(url);
        g_creating = true;
      } else {
        consumed = false;  // browser belum jadi, coba lagi frame depan
      }
    }
    if (consumed) {
      std::lock_guard<std::mutex> lk(g_mtx);
      if (g_pendingUrl == url) g_hasPendingUrl = false;
    }
  }

  if (!br) return;

  int a = g_navAction.exchange(-1);
  if (a == 0) br->GoBack();
  else if (a == 1) br->GoForward();
  else if (a == 2) br->Reload();

  int mu = g_muteReq.exchange(-1);
  if (mu >= 0) br->GetHost()->SetAudioMuted(mu != 0);

  static int lw = 0, lh = 0;
  int w = g_rw.load(), h = g_rh.load();
  if (w != lw || h != lh) {
    lw = w;
    lh = h;
    br->GetHost()->WasResized();
  }

  static bool lastVis = true;
  bool vis = g_visible.load();
  if (vis != lastVis) {
    lastVis = vis;
    br->GetHost()->WasHidden(!vis);
    br->GetHost()->SendFocusEvent(vis);
  }
}

static void Frame(IDirect3DDevice9* dev) {
  if (g_frameDone) return;
  if (!IsBackbufferTarget(dev)) return;
  g_frameDone = true;

  if (!g_origProc) {
    D3DDEVICE_CREATION_PARAMETERS p;
    if (SUCCEEDED(dev->GetCreationParameters(&p))) InstallWndProc(p.hFocusWindow);
  }

  ProcessCommands();
  if (g_cefInit) CefDoMessageLoopWork();
  if (g_visible.load()) DrawPad(dev);
}

// ---------------------------------------------------------------------------
// Hook D3D9 (patch vtable)
// ---------------------------------------------------------------------------
typedef HRESULT(STDMETHODCALLTYPE* EndScene_t)(IDirect3DDevice9*);
typedef HRESULT(STDMETHODCALLTYPE* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*,
                                              HWND, const RGNDATA*);
static EndScene_t oEndScene = nullptr;
static Present_t oPresent = nullptr;

static HRESULT STDMETHODCALLTYPE HkEndScene(IDirect3DDevice9* d) {
  Frame(d);
  return oEndScene(d);
}

static HRESULT STDMETHODCALLTYPE HkPresent(IDirect3DDevice9* d, const RECT* a, const RECT* b,
                                           HWND c, const RGNDATA* e) {
  g_frameDone = false;
  return oPresent(d, a, b, c, e);
}

static bool PatchVtbl(void** vtbl, int idx, void* hook, void** orig) {
  DWORD old;
  if (!VirtualProtect(&vtbl[idx], sizeof(void*), PAGE_READWRITE, &old)) return false;
  *orig = vtbl[idx];
  vtbl[idx] = hook;
  VirtualProtect(&vtbl[idx], sizeof(void*), old, &old);
  return true;
}

// Alamat pointer IDirect3DDevice9 di GTA SA 1.0 US (dipakai SA-MP 0.3.7)
static IDirect3DDevice9** const kDevicePtr = reinterpret_cast<IDirect3DDevice9**>(0xC97C28);

static DWORD WINAPI HookThread(LPVOID) {
  Log("ipadcef.asi dimuat. Menunggu device D3D9...");
  if (IsBadReadPtr(kDevicePtr, sizeof(void*))) {
    Log("Alamat device tidak valid: bukan GTA SA 1.0 US?");
    return 0;
  }
  IDirect3DDevice9* dev = nullptr;
  for (int i = 0; i < 600 && !dev; ++i) {  // maks ~5 menit
    dev = *kDevicePtr;
    if (!dev) Sleep(500);
  }
  if (!dev) {
    Log("Device D3D9 tidak ditemukan.");
    return 0;
  }
  Sleep(3000);  // beri waktu SA-MP selesai memasang hook-nya sendiri
  dev = *kDevicePtr;
  void** vtbl = *reinterpret_cast<void***>(dev);
  bool ok1 = PatchVtbl(vtbl, 42, (void*)HkEndScene, (void**)&oEndScene);
  bool ok2 = PatchVtbl(vtbl, 17, (void*)HkPresent, (void**)&oPresent);
  Log("Hook EndScene=%d Present=%d", (int)ok1, (int)ok2);
  return 0;
}

// ---------------------------------------------------------------------------
// Fungsi export (dipanggil dari Lua)
// ---------------------------------------------------------------------------
extern "C" {

__declspec(dllexport) void ipad_open(const char* url, int x, int y, int w, int h) {
  if (w < 200) w = 200;
  if (h < 150) h = 150;
  g_rx = x;
  g_ry = y;
  g_rw = w;
  g_rh = h;
  {
    std::lock_guard<std::mutex> lk(g_mtx);
    g_pendingUrl = url ? url : "";
    g_hasPendingUrl = !g_pendingUrl.empty();
  }
  g_visible = true;
}

__declspec(dllexport) void ipad_set_rect(int x, int y, int w, int h) {
  g_rx = x;
  g_ry = y;
  g_rw = w < 200 ? 200 : w;
  g_rh = h < 150 ? 150 : h;
}

__declspec(dllexport) void ipad_navigate(const char* url) {
  std::lock_guard<std::mutex> lk(g_mtx);
  g_pendingUrl = url ? url : "";
  g_hasPendingUrl = !g_pendingUrl.empty();
}

__declspec(dllexport) void ipad_show(int visible) { g_visible = (visible != 0); }
__declspec(dllexport) void ipad_nav(int action) { g_navAction = action; }
__declspec(dllexport) void ipad_mute(int muted) { g_muteReq = muted ? 1 : 0; }
__declspec(dllexport) int ipad_status(void) { return g_status.load(); }
__declspec(dllexport) int ipad_poll(void) { return g_poll.exchange(0); }

}  // extern "C"

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_module = h;
    DisableThreadLibraryCalls(h);
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(h, p, MAX_PATH);
    std::wstring s = p;
    size_t pos = s.find_last_of(L"\\/");
    if (pos != std::wstring::npos) s = s.substr(0, pos);
    g_dir = s + L"\\ipadcef";
    CreateThread(nullptr, 0, HookThread, nullptr, 0, nullptr);
  }
  return TRUE;
}
