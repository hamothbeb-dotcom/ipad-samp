// ipadcef_helper.exe - proses anak CEF (renderer, GPU, dll)
#include <windows.h>
#include "include/cef_app.h"

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
  CefMainArgs main_args(hInstance);
  return CefExecuteProcess(main_args, nullptr, nullptr);
}
