#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

#include "include/capi/cef_app_capi.h"
#include "include/capi/cef_browser_capi.h"
#include "include/capi/cef_crash_util_capi.h"
#include "include/capi/cef_life_span_handler_capi.h"
#include "include/capi/cef_request_handler_capi.h"
#include "include/internal/cef_app_win.h"
#include "include/internal/cef_types_win.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define WM_APP_CREATE_NEXT (WM_APP + 1)
#define WM_APP_FINISH (WM_APP + 2)
#define WM_APP_RECOVER_RENDERER (WM_APP + 3)
#define TIMER_RESTART 1
#define TIMER_DURATION 2
#define TIMER_FORCE_EXIT 3
#define TIMER_NAVIGATE 4
#define FORCE_EXIT_MS 10000

typedef int (*cef_execute_process_fn)(const cef_main_args_t*,
                                      cef_app_t*,
                                      void*);
typedef int (*cef_initialize_fn)(const cef_main_args_t*,
                                 const cef_settings_t*,
                                 cef_app_t*,
                                 void*);
typedef void (*cef_shutdown_fn)(void);
typedef void (*cef_run_message_loop_fn)(void);
typedef void (*cef_quit_message_loop_fn)(void);
typedef void (*cef_enable_highdpi_support_fn)(void);
typedef int (*cef_browser_host_create_browser_fn)(
    const cef_window_info_t*,
    cef_client_t*,
    const cef_string_t*,
    const cef_browser_settings_t*,
    cef_dictionary_value_t*,
    cef_request_context_t*);
typedef int (*cef_crash_reporting_enabled_fn)(void);
typedef void (*cef_set_crash_key_value_fn)(const cef_string_t*,
                                           const cef_string_t*);
typedef int (*cef_string_utf16_set_fn)(const char16*,
                                       size_t,
                                       cef_string_t*,
                                       int);
typedef void (*cef_string_utf16_clear_fn)(cef_string_t*);

typedef struct {
  HMODULE module;
  cef_execute_process_fn execute_process;
  cef_initialize_fn initialize;
  cef_shutdown_fn shutdown;
  cef_run_message_loop_fn run_message_loop;
  cef_quit_message_loop_fn quit_message_loop;
  cef_enable_highdpi_support_fn enable_highdpi_support;
  cef_browser_host_create_browser_fn browser_host_create_browser;
  cef_crash_reporting_enabled_fn crash_reporting_enabled;
  cef_set_crash_key_value_fn set_crash_key_value;
  cef_string_utf16_set_fn string_utf16_set;
  cef_string_utf16_clear_fn string_utf16_clear;
} CefApi;

typedef struct {
  wchar_t exe_dir[MAX_PATH];
  wchar_t web_url[32768];
  wchar_t log_path[MAX_PATH];
  wchar_t data_dir[MAX_PATH];
  wchar_t cache_dir[MAX_PATH];
  char mode[32];
  char page_mode[32];
  UINT restart_ms;
  UINT navigation_ms;
  UINT duration_seconds;
  int remote_debugging_port;
  int rss_mb;
  int object_count;
  int context_count;
  int pad_count;
  int restart_iterations;
  int restart_mode;
  int show_help;
} DemoOptions;

static CefApi g_api;
static DemoOptions g_options;
static cef_main_args_t g_main_args;
static cef_settings_t g_settings;
static cef_browser_settings_t g_browser_settings;
static cef_app_t g_app;
static cef_client_t g_client;
static cef_life_span_handler_t g_life_span_handler;
static cef_request_handler_t g_request_handler;
static HWND g_main_window;
static cef_browser_t* g_browser;
static FILE* g_log_file;
static int g_closing;
static int g_restart_pending;
static int g_restart_left;
static int g_cycle;
static int g_saw_renderer_crash;

static void LogEvent(const char* format, ...);
static void JoinPath(wchar_t* output,
                     size_t output_count,
                     const wchar_t* directory,
                     const wchar_t* child);

static void CEF_CALLBACK BaseAddRef(cef_base_ref_counted_t* self) {
  (void)self;
}

static int CEF_CALLBACK BaseRelease(cef_base_ref_counted_t* self) {
  (void)self;
  return 0;
}

static int CEF_CALLBACK BaseHasOneRef(cef_base_ref_counted_t* self) {
  (void)self;
  return 1;
}

static int CEF_CALLBACK BaseHasAtLeastOneRef(cef_base_ref_counted_t* self) {
  (void)self;
  return 1;
}

static void InitBase(cef_base_ref_counted_t* base, size_t size) {
  memset(base, 0, size);
  base->size = size;
  base->add_ref = BaseAddRef;
  base->release = BaseRelease;
  base->has_one_ref = BaseHasOneRef;
  base->has_at_least_one_ref = BaseHasAtLeastOneRef;
}

static int SetCefString(cef_string_t* output, const wchar_t* value) {
  return g_api.string_utf16_set((const char16*)value, wcslen(value), output, 1);
}

static int SetCefStringUtf8(cef_string_t* output, const char* value) {
  wchar_t wide[128];
  if (!MultiByteToWideChar(CP_UTF8, 0, value, -1, wide, ARRAY_LEN(wide))) {
    return 0;
  }
  return SetCefString(output, wide);
}

static void ClearSettingsStrings(void) {
  cef_string_t* strings[] = {
      &g_settings.browser_subprocess_path,
      &g_settings.log_file,
      &g_settings.cache_path,
      &g_settings.root_cache_path,
  };
  size_t i;
  for (i = 0; i < ARRAY_LEN(strings); ++i) {
    if (strings[i]->dtor) {
      g_api.string_utf16_clear(strings[i]);
    }
  }
}

static void JoinPath(wchar_t* output,
                     size_t output_count,
                     const wchar_t* directory,
                     const wchar_t* child) {
  _snwprintf(output, output_count, L"%ls\\%ls", directory, child);
  output[output_count - 1] = L'\0';
}

static int GetExecutableInfo(wchar_t* directory, size_t directory_count) {
  wchar_t path[MAX_PATH];
  wchar_t* slash;
  DWORD length = GetModuleFileNameW(NULL, path, ARRAY_LEN(path));
  if (length == 0 || length >= ARRAY_LEN(path)) {
    return 0;
  }
  slash = wcsrchr(path, L'\\');
  if (!slash) {
    return 0;
  }
  *slash = L'\0';
  wcsncpy(directory, path, directory_count);
  directory[directory_count - 1] = L'\0';
  return 1;
}

static void MakeFileUrl(wchar_t* output,
                        size_t output_count,
                        const wchar_t* file_path,
                        const char* mode,
                        int rss_mb,
                        int object_count,
                        int context_count,
                        int pad_count,
                        UINT navigation_ms) {
  size_t i;
  size_t used;
  _snwprintf(output, output_count, L"file:///%ls", file_path);
  output[output_count - 1] = L'\0';
  for (i = 0; output[i] != L'\0'; ++i) {
    if (output[i] == L'\\') {
      output[i] = L'/';
    }
  }
  used = wcslen(output);
  _snwprintf(output + used,
             output_count - used,
             L"?mode=%hs&rss_mb=%d&objects=%d&contexts=%d&pad=%d&reload_ms=%u",
             mode, rss_mb, object_count, context_count, pad_count,
             navigation_ms);
  output[output_count - 1] = L'\0';
}

static void PrintHelp(void) {
  printf(
      "CEF renderer stress harness\r\n"
      "\r\n"
      "Options:\r\n"
      "  --mode=all|basic|compositor|canvas|webgl|dom|workers|rss|rss-reload|rss-reload-renderer|heap-reload|per-context-reload|per-context-loop|process-fanout|reload|restart\r\n"
      "  --rss-mb=N            Retain N MiB of renderer ArrayBuffer memory\r\n"
      "  --objects=N           Objects in each marking realm (default: 12000)\r\n"
      "  --contexts=N          Marking realms per round (default: 8)\r\n"
      "  --pad=N               Retained young-generation padding objects\r\n"
      "  --iterations=N       Browser restarts in restart mode (default: 20)\r\n"
      "  --restart-ms=N       Delay between restarts (default: 500)\r\n"
      "  --navigation-ms=N    Native reload interval for GC reload modes\r\n"
      "  --duration=N         Stop the stress run after N seconds (0 is unlimited)\r\n"
      "  --remote-debugging-port=N  Enable Chromium remote debugging\r\n"
      "  --url=URL            Load a custom URL instead of web/index.html\r\n"
      "  --disable-gpu        Passed through to Chromium/CEF\r\n"
      "  --single-process     Passed through to Chromium/CEF\r\n"
      "  --help               Show this text\r\n");
}

static int ParseInt(const wchar_t* value) {
  wchar_t* end = NULL;
  long result = wcstol(value, &end, 10);
  if (end == value || *end != L'\0') {
    return -1;
  }
  return (int)result;
}

static void CopyAscii(char* output, size_t output_count, const wchar_t* source) {
  WideCharToMultiByte(CP_UTF8, 0, source, -1, output, (int)output_count, NULL,
                      NULL);
  output[output_count - 1] = '\0';
}

static int ParseOptions(int argc, wchar_t** argv) {
  int i;
  g_options.restart_iterations = -1;
  g_options.restart_ms = 500;
  g_options.navigation_ms = 30000;
  g_options.rss_mb = 0;
  g_options.object_count = 12000;
  g_options.context_count = 8;
  g_options.pad_count = 0;
  strcpy(g_options.mode, "all");
  strcpy(g_options.page_mode, "all");

  for (i = 1; i < argc; ++i) {
    const wchar_t* arg = argv[i];
    if (wcsncmp(arg, L"--mode=", 7) == 0) {
      CopyAscii(g_options.mode, ARRAY_LEN(g_options.mode), arg + 7);
      strcpy(g_options.page_mode, g_options.mode);
      if (strcmp(g_options.mode, "restart") == 0) {
        g_options.restart_mode = 1;
        strcpy(g_options.page_mode, "all");
      }
    } else if (wcsncmp(arg, L"--iterations=", 13) == 0) {
      int value = ParseInt(arg + 13);
      if (value < 0) {
        fprintf(stderr, "Invalid --iterations value\r\n");
        return 0;
      }
      g_options.restart_iterations = value;
    } else if (wcsncmp(arg, L"--restart-ms=", 13) == 0) {
      int value = ParseInt(arg + 13);
      if (value < 50 || value > 600000) {
        fprintf(stderr, "--restart-ms must be between 50 and 600000\r\n");
        return 0;
      }
      g_options.restart_ms = (UINT)value;
    } else if (wcsncmp(arg, L"--navigation-ms=", 16) == 0) {
      int value = ParseInt(arg + 16);
      if (value < 100 || value > 600000) {
        fprintf(stderr, "--navigation-ms must be between 100 and 600000\r\n");
        return 0;
      }
      g_options.navigation_ms = (UINT)value;
    } else if (wcsncmp(arg, L"--duration=", 11) == 0) {
      int value = ParseInt(arg + 11);
      if (value < 0) {
        fprintf(stderr, "Invalid --duration value\r\n");
        return 0;
      }
      g_options.duration_seconds = (UINT)value;
    } else if (wcsncmp(arg, L"--rss-mb=", 9) == 0) {
      int value = ParseInt(arg + 9);
      if (value < 16 || value > 8192) {
        fprintf(stderr, "--rss-mb must be between 16 and 8192\r\n");
        return 0;
      }
      g_options.rss_mb = value;
    } else if (wcsncmp(arg, L"--objects=", 10) == 0) {
      int value = ParseInt(arg + 10);
      if (value < 1 || value > 1000000) {
        fprintf(stderr, "--objects must be between 1 and 1000000\\r\\n");
        return 0;
      }
      g_options.object_count = value;
    } else if (wcsncmp(arg, L"--contexts=", 11) == 0) {
      int value = ParseInt(arg + 11);
      if (value < 1 || value > 64) {
        fprintf(stderr, "--contexts must be between 1 and 64\\r\\n");
        return 0;
      }
      g_options.context_count = value;
    } else if (wcsncmp(arg, L"--pad=", 6) == 0) {
      int value = ParseInt(arg + 6);
      if (value < 0 || value > 1000000) {
        fprintf(stderr, "--pad must be between 0 and 1000000\\r\\n");
        return 0;
      }
      g_options.pad_count = value;
    } else if (wcsncmp(arg, L"--remote-debugging-port=", 24) == 0) {
      int value = ParseInt(arg + 24);
      if (value < 0 || value > 65535) {
        fprintf(stderr, "Invalid remote debugging port\r\n");
        return 0;
      }
      g_options.remote_debugging_port = value;
    } else if (wcscmp(arg, L"--help") == 0 || wcscmp(arg, L"-h") == 0) {
      g_options.show_help = 1;
    }
  }

  if (g_options.restart_mode && g_options.restart_iterations < 0) {
    g_options.restart_iterations = 20;
  }
  if (g_options.restart_iterations < 0) {
    g_options.restart_iterations = 0;
  }
  return 1;
}

static void LoadLibraryPath(void) {
  wchar_t path[MAX_PATH];
  JoinPath(path, ARRAY_LEN(path), g_options.exe_dir, L"libcef.dll");
  g_api.module = LoadLibraryW(path);
}

static int IsExecutableProtection(DWORD protect) {
  switch (protect & 0xff) {
    case PAGE_EXECUTE:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
      return 1;
    default:
      return 0;
  }
}

static void RunLoadedPePageChurn(DWORD sleep_ms) {
  BYTE* base = (BYTE*)g_api.module;
  IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
  IMAGE_NT_HEADERS32* nt;
  DWORD image_size;
  if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return;
  }
  nt = (IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
    return;
  }
  image_size = nt->OptionalHeader.SizeOfImage;
  for (;;) {
    DWORD offset;
    for (offset = 0; offset < image_size; offset += 0x4000) {
      MEMORY_BASIC_INFORMATION info;
      BYTE* address = base + offset;
      DWORD old_protect = 0;
      if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info) ||
          info.State != MEM_COMMIT || info.Type != MEM_IMAGE ||
          info.AllocationBase != base ||
          !IsExecutableProtection(info.Protect)) {
        continue;
      }
      if (VirtualProtect(address, 0x1000, PAGE_EXECUTE_READWRITE,
                         &old_protect)) {
        VirtualProtect(address, 0x1000, old_protect, &old_protect);
      }
    }
    Sleep(sleep_ms);
  }
}

static DWORD WINAPI CodePageChurnThread(void* unused) {
  static const BYTE return_one[] = {0xb8, 0x01, 0x00, 0x00, 0x00, 0xc3};
  BYTE* region;
  DWORD old_protect;
  DWORD sleep_ms = 1;
  wchar_t delay_text[16] = {0};
  wchar_t pe_text[8] = {0};
  wchar_t sleep_text[16] = {0};
  int (*execute_page)(void);
  int (*execute_page1)(void);
  int (*execute_page2)(void);
  int (*execute_page3)(void);
  (void)unused;
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
  if (GetEnvironmentVariableW(L"CEF_CODE_PAGE_CHURN_DELAY_MS", delay_text,
                              ARRAY_LEN(delay_text))) {
    Sleep((DWORD)wcstoul(delay_text, NULL, 10));
  }
  if (GetEnvironmentVariableW(L"CEF_CODE_PAGE_CHURN_INTERVAL_MS", sleep_text,
                              ARRAY_LEN(sleep_text))) {
    sleep_ms = (DWORD)wcstoul(sleep_text, NULL, 10);
  }
  if (GetEnvironmentVariableW(L"CEF_PE_CODE_PAGE_CHURN", pe_text,
                              ARRAY_LEN(pe_text)) &&
      wcscmp(pe_text, L"1") == 0) {
    RunLoadedPePageChurn(sleep_ms);
  }
  region = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT,
                        PAGE_EXECUTE_READWRITE);
  if (!region) {
    return 0;
  }
  CopyMemory(region, return_one, sizeof(return_one));
  CopyMemory(region + 0x1000, return_one, sizeof(return_one));
  CopyMemory(region + 0x2000, return_one, sizeof(return_one));
  CopyMemory(region + 0x3000, return_one, sizeof(return_one));
  execute_page = (int (*)(void))(void*)region;
  execute_page1 = (int (*)(void))(void*)(region + 0x1000);
  execute_page2 = (int (*)(void))(void*)(region + 0x2000);
  execute_page3 = (int (*)(void))(void*)(region + 0x3000);
  FlushInstructionCache(GetCurrentProcess(), region, 0x4000);
  (void)execute_page1();
  (void)execute_page2();
  (void)execute_page3();
  for (;;) {
    (void)execute_page();
    VirtualProtect(region + 0x1000, 0x3000, PAGE_READONLY, &old_protect);
    VirtualProtect(region + 0x1000, 0x3000, PAGE_EXECUTE_READ,
                   &old_protect);
    VirtualProtect(region + 0x1000, 0x3000, PAGE_EXECUTE_READWRITE,
                   &old_protect);
    FlushInstructionCache(GetCurrentProcess(), region, 0x4000);
    Sleep(sleep_ms);
  }
}

static void StartCodePageChurn(void) {
  wchar_t enabled[8] = {0};
  HANDLE thread;
  if (!GetEnvironmentVariableW(L"CEF_CODE_PAGE_CHURN", enabled,
                               ARRAY_LEN(enabled)) ||
      wcscmp(enabled, L"1") != 0 ||
      wcsstr(GetCommandLineW(), L"--type=renderer") == NULL) {
    return;
  }
  thread = CreateThread(NULL, 0, CodePageChurnThread, NULL, 0, NULL);
  if (thread) {
    CloseHandle(thread);
  }
}

static int LoadCefApi(void) {
#define LOAD_REQUIRED(field, name)                                            \
  do {                                                                        \
    g_api.field = (void*)GetProcAddress(g_api.module, name);                  \
    if (!g_api.field) {                                                       \
      fprintf(stderr, "Missing %s in libcef.dll\r\n", name);                 \
      return 0;                                                               \
    }                                                                         \
  } while (0)

  LOAD_REQUIRED(execute_process, "cef_execute_process");
  LOAD_REQUIRED(initialize, "cef_initialize");
  LOAD_REQUIRED(shutdown, "cef_shutdown");
  LOAD_REQUIRED(run_message_loop, "cef_run_message_loop");
  LOAD_REQUIRED(quit_message_loop, "cef_quit_message_loop");
  LOAD_REQUIRED(enable_highdpi_support, "cef_enable_highdpi_support");
  LOAD_REQUIRED(browser_host_create_browser,
                "cef_browser_host_create_browser");
  LOAD_REQUIRED(string_utf16_set, "cef_string_utf16_set");
  LOAD_REQUIRED(string_utf16_clear, "cef_string_utf16_clear");
  LOAD_REQUIRED(crash_reporting_enabled, "cef_crash_reporting_enabled");
  LOAD_REQUIRED(set_crash_key_value, "cef_set_crash_key_value");
#undef LOAD_REQUIRED
  return 1;
}

static void AppendSwitch(cef_command_line_t* command_line,
                         const char* name) {
  cef_string_t value = {0};
  if (SetCefStringUtf8(&value, name)) {
    command_line->append_switch(command_line, &value);
    g_api.string_utf16_clear(&value);
  }
}

static void CEF_CALLBACK OnBeforeCommandLineProcessing(
    cef_app_t* self,
    const cef_string_t* process_type,
    cef_command_line_t* command_line) {
  (void)self;
  (void)process_type;
  AppendSwitch(command_line, "disable-background-timer-throttling");
  AppendSwitch(command_line, "disable-backgrounding-occluded-windows");
  AppendSwitch(command_line, "disable-renderer-backgrounding");
}

static void ScheduleFinalShutdown(void) {
  if (g_main_window) {
    PostMessageW(g_main_window, WM_APP_FINISH, 0, 0);
  }
}

static void FinishShutdown(void);

static void RequestClose(int restart_pending) {
  cef_browser_host_t* host;
  if (g_closing) {
    return;
  }
  g_closing = 1;
  g_restart_pending = restart_pending;
  if (g_saw_renderer_crash && !restart_pending) {
    LogEvent("skipping-browser-close-after-renderer-crash");
    FinishShutdown();
    return;
  }
  SetTimer(g_main_window, TIMER_FORCE_EXIT, FORCE_EXIT_MS, NULL);
  if (!g_browser) {
    ScheduleFinalShutdown();
    return;
  }
  host = g_browser->get_host(g_browser);
  if (!host) {
    ScheduleFinalShutdown();
    return;
  }
  host->close_browser(host, 1);
  host->base.release(&host->base);
}

static int IsGcReloadMode(void) {
  return strcmp(g_options.mode, "heap-reload") == 0 ||
         strcmp(g_options.mode, "per-context-reload") == 0;
}

static int IsProcessFanoutMode(void) {
  return strcmp(g_options.mode, "process-fanout") == 0;
}

static int IsPerContextLoopMode(void) {
  return strcmp(g_options.mode, "per-context-loop") == 0;
}

static void CEF_CALLBACK OnAfterCreated(cef_life_span_handler_t* self,
                                        cef_browser_t* browser) {
  (void)self;
  browser->base.add_ref(&browser->base);
  g_browser = browser;
  g_closing = 0;
  ++g_cycle;
  LogEvent("browser-created cycle=%d pid=%lu", g_cycle,
           (unsigned long)GetCurrentProcessId());
  if (g_options.restart_mode) {
    SetTimer(g_main_window, TIMER_RESTART, g_options.restart_ms, NULL);
  }
  if (IsGcReloadMode()) {
    SetTimer(g_main_window, TIMER_NAVIGATE, g_options.navigation_ms, NULL);
  }
}

static int CEF_CALLBACK OnBeforePopup(
    cef_life_span_handler_t* self,
    cef_browser_t* browser,
    cef_frame_t* frame,
    const cef_string_t* target_url,
    const cef_string_t* target_frame_name,
    cef_window_open_disposition_t target_disposition,
    int user_gesture,
    const cef_popup_features_t* popup_features,
    cef_window_info_t* window_info,
    cef_client_t** client,
    cef_browser_settings_t* settings,
    cef_dictionary_value_t** extra_info,
    int* no_javascript_access) {
  (void)self;
  (void)browser;
  (void)frame;
  (void)target_url;
  (void)target_frame_name;
  (void)target_disposition;
  (void)user_gesture;
  (void)popup_features;
  (void)window_info;
  (void)client;
  (void)settings;
  (void)extra_info;
  (void)no_javascript_access;
  return 1;
}

static int CEF_CALLBACK OnBrowserDoClose(cef_life_span_handler_t* self,
                                         cef_browser_t* browser) {
  (void)self;
  (void)browser;
  return 1;
}

static void CEF_CALLBACK OnBeforeClose(cef_life_span_handler_t* self,
                                       cef_browser_t* browser) {
  (void)self;
  KillTimer(g_main_window, TIMER_RESTART);
  KillTimer(g_main_window, TIMER_NAVIGATE);
  KillTimer(g_main_window, TIMER_FORCE_EXIT);
  if (g_browser) {
    g_browser->base.release(&g_browser->base);
    g_browser = NULL;
  }
  (void)browser;
  LogEvent("browser-closed cycle=%d restart_pending=%d remaining=%d", g_cycle,
           g_restart_pending, g_restart_left);
  if (g_restart_pending && g_restart_left > 0) {
    --g_restart_left;
    PostMessageW(g_main_window, WM_APP_CREATE_NEXT, 0, 0);
  } else {
    ScheduleFinalShutdown();
  }
}

static void CEF_CALLBACK OnRenderProcessTerminated(
    cef_request_handler_t* self,
    cef_browser_t* browser,
    cef_termination_status_t status) {
  (void)self;
  (void)browser;
  g_saw_renderer_crash = 1;
  LogEvent("render-process-terminated status=%d (0=abnormal, 1=killed, "
           "2=crashed, 3=oom)",
           (int)status);
  fprintf(stderr,
          "render-process-terminated status=%d (0=abnormal, 1=killed, "
          "2=crashed, 3=oom)\r\n",
          (int)status);
  fflush(stderr);
  if (!g_closing &&
      (strcmp(g_options.mode, "rss-reload") == 0 ||
       strcmp(g_options.mode, "rss-reload-renderer") == 0 ||
       IsGcReloadMode() || IsPerContextLoopMode() || IsProcessFanoutMode())) {
    LogEvent("scheduling-renderer-recovery");
    PostMessageW(g_main_window, WM_APP_RECOVER_RENDERER, 0, 0);
  }
}

static void RecoverRenderer(void) {
  if (!g_browser || !g_browser->is_valid(g_browser)) {
    LogEvent("renderer-recovery-skipped-invalid-browser");
    return;
  }
  LogEvent("reloading-renderer-after-termination");
  g_browser->reload(g_browser);
}

static cef_life_span_handler_t* CEF_CALLBACK GetLifeSpanHandler(
    cef_client_t* self) {
  (void)self;
  return &g_life_span_handler;
}

static cef_request_handler_t* CEF_CALLBACK GetRequestHandler(
    cef_client_t* self) {
  (void)self;
  return &g_request_handler;
}

static void InitializeHandlers(void) {
  InitBase(&g_app.base, sizeof(g_app));
  g_app.on_before_command_line_processing = OnBeforeCommandLineProcessing;

  InitBase(&g_life_span_handler.base, sizeof(g_life_span_handler));
  g_life_span_handler.on_before_popup = OnBeforePopup;
  g_life_span_handler.on_after_created = OnAfterCreated;
  g_life_span_handler.do_close = OnBrowserDoClose;
  g_life_span_handler.on_before_close = OnBeforeClose;

  InitBase(&g_request_handler.base, sizeof(g_request_handler));
  g_request_handler.on_render_process_terminated = OnRenderProcessTerminated;

  InitBase(&g_client.base, sizeof(g_client));
  g_client.get_life_span_handler = GetLifeSpanHandler;
  g_client.get_request_handler = GetRequestHandler;
}

static void CreateBrowser(void) {
  cef_window_info_t window_info = {0};
  cef_string_t url = {0};
  cef_string_t title = {0};
  RECT rect;
  int created;

  if (!g_main_window || !IsWindow(g_main_window)) {
    return;
  }
  if (g_cycle > 0 && g_restart_left == 0) {
    ScheduleFinalShutdown();
    return;
  }

  GetClientRect(g_main_window, &rect);
  window_info.style = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN |
                      WS_CLIPSIBLINGS;
  window_info.bounds.x = 0;
  window_info.bounds.y = 0;
  window_info.bounds.width = rect.right - rect.left;
  window_info.bounds.height = rect.bottom - rect.top;
  window_info.parent_window = g_main_window;

  SetCefString(&url, g_options.web_url);
  SetCefString(&title, L"CEF renderer stress surface");
  window_info.window_name = title;
  created = g_api.browser_host_create_browser(
      &window_info, &g_client, &url, &g_browser_settings, NULL, NULL);
  g_api.string_utf16_clear(&url);
  g_api.string_utf16_clear(&title);
  if (!created) {
    LogEvent("browser-create-failed");
    ScheduleFinalShutdown();
  }
}

static void FinishShutdown(void) {
  if (g_main_window && IsWindow(g_main_window)) {
    KillTimer(g_main_window, TIMER_RESTART);
    KillTimer(g_main_window, TIMER_DURATION);
    KillTimer(g_main_window, TIMER_FORCE_EXIT);
    DestroyWindow(g_main_window);
    g_main_window = NULL;
  }
  g_api.quit_message_loop();
}

static void ReloadAfterRendererCrash(void) {
  if (!g_browser || !g_browser->is_valid(g_browser)) {
    RequestClose(0);
    return;
  }
  LogEvent("reloading-after-renderer-crash remaining=%d", g_restart_left);
  g_browser->reload(g_browser);
  SetTimer(g_main_window, TIMER_RESTART, g_options.restart_ms, NULL);
}

static LRESULT CALLBACK WindowProc(HWND hwnd,
                                   UINT message,
                                   WPARAM wparam,
                                   LPARAM lparam) {
  switch (message) {
    case WM_SIZE:
      if (g_browser && wparam != SIZE_MINIMIZED) {
        cef_browser_host_t* host = g_browser->get_host(g_browser);
        if (host) {
          HWND child = host->get_window_handle(host);
          if (child) {
            MoveWindow(child, 0, 0, LOWORD(lparam), HIWORD(lparam), TRUE);
          }
          host->base.release(&host->base);
        }
      }
      return 0;
    case WM_CLOSE:
      RequestClose(0);
      return 0;
    case WM_TIMER:
      if (wparam == TIMER_RESTART) {
        KillTimer(hwnd, TIMER_RESTART);
        if (g_saw_renderer_crash && g_restart_left > 0) {
          --g_restart_left;
          ReloadAfterRendererCrash();
        } else if (g_saw_renderer_crash) {
          RequestClose(0);
        } else {
          RequestClose(1);
        }
      } else if (wparam == TIMER_DURATION) {
        KillTimer(hwnd, TIMER_DURATION);
        LogEvent("duration-expired");
        RequestClose(0);
      } else if (wparam == TIMER_FORCE_EXIT) {
        KillTimer(hwnd, TIMER_FORCE_EXIT);
        LogEvent("forced-shutdown-after-close-timeout");
        FinishShutdown();
      } else if (wparam == TIMER_NAVIGATE) {
        if (g_browser && g_browser->is_valid(g_browser)) {
          LogEvent("native-navigation-during-gc cycle=%d", g_cycle);
          g_browser->reload(g_browser);
        }
      }
      return 0;
    case WM_APP_CREATE_NEXT:
      CreateBrowser();
      return 0;
    case WM_APP_RECOVER_RENDERER:
      RecoverRenderer();
      return 0;
    case WM_APP_FINISH:
      FinishShutdown();
      return 0;
    case WM_DESTROY:
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

static int CreateMainWindow(HINSTANCE instance) {
  WNDCLASSEXW window_class = {0};
  RECT rect = {0, 0, 1280, 800};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
  window_class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  window_class.lpszClassName = L"CefRendererStressWindow";
  if (!RegisterClassExW(&window_class)) {
    return 0;
  }
  AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);
  g_main_window = CreateWindowExW(
      0, window_class.lpszClassName, L"CEF renderer stress harness",
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, CW_USEDEFAULT,
      CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, NULL, NULL,
      instance, NULL);
  if (!g_main_window) {
    return 0;
  }
  ShowWindow(g_main_window, SW_SHOW);
  UpdateWindow(g_main_window);
  return 1;
}

static FILE* OpenLog(void) {
  FILE* file = _wfopen(g_options.log_path, L"a");
  if (!file) {
    file = fopen("cef-renderer-stress.log", "a");
  }
  return file;
}

static void LogEvent(const char* format, ...) {
  va_list args;
  time_t now;
  struct tm local_time;
  char timestamp[32];
  if (!g_log_file) {
    return;
  }
  now = time(NULL);
  {
    struct tm* converted = localtime(&now);
    if (converted) {
      local_time = *converted;
    } else {
      memset(&local_time, 0, sizeof(local_time));
    }
  }
  strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &local_time);
  fprintf(g_log_file, "%s ", timestamp);
  va_start(args, format);
  vfprintf(g_log_file, format, args);
  va_end(args);
  fputc('\n', g_log_file);
  fflush(g_log_file);
}

static int ConfigurePaths(HINSTANCE instance) {
  wchar_t web_path[MAX_PATH];
  wchar_t browser_exe[MAX_PATH];
  wchar_t* url_arg = NULL;
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  int i;

  if (!argv) {
    return 0;
  }
  if (!ParseOptions(argc, argv)) {
    LocalFree(argv);
    return 0;
  }
  for (i = 1; i < argc; ++i) {
    if (wcsncmp(argv[i], L"--url=", 6) == 0) {
      url_arg = argv[i] + 6;
    }
  }
  if (g_options.show_help) {
    PrintHelp();
    LocalFree(argv);
    return -1;
  }

  if (!GetExecutableInfo(g_options.exe_dir, ARRAY_LEN(g_options.exe_dir))) {
    LocalFree(argv);
    return 0;
  }
  SetCurrentDirectoryW(g_options.exe_dir);

  JoinPath(web_path, ARRAY_LEN(web_path), g_options.exe_dir,
           L"web\\index.html");
  if (url_arg) {
    wcsncpy(g_options.web_url, url_arg, ARRAY_LEN(g_options.web_url));
    g_options.web_url[ARRAY_LEN(g_options.web_url) - 1] = L'\0';
  } else {
    MakeFileUrl(g_options.web_url, ARRAY_LEN(g_options.web_url), web_path,
                g_options.page_mode, g_options.rss_mb, g_options.object_count,
                g_options.context_count, g_options.pad_count,
                g_options.navigation_ms);
  }
  LocalFree(argv);

  JoinPath(g_options.log_path, ARRAY_LEN(g_options.log_path), g_options.exe_dir,
           L"cef-renderer-stress.log");
  JoinPath(g_options.data_dir, ARRAY_LEN(g_options.data_dir), g_options.exe_dir,
           L"stress-data");
  JoinPath(g_options.cache_dir, ARRAY_LEN(g_options.cache_dir),
           g_options.data_dir, L"webdata");
  JoinPath(browser_exe, ARRAY_LEN(browser_exe), g_options.exe_dir,
           L"cef-renderer-stress.exe");
  CreateDirectoryW(g_options.data_dir, NULL);
  CreateDirectoryW(g_options.cache_dir, NULL);

  memset(&g_settings, 0, sizeof(g_settings));
  g_settings.size = sizeof(g_settings);
  g_settings.no_sandbox = 1;
  g_settings.log_severity = LOGSEVERITY_INFO;
  g_settings.remote_debugging_port = g_options.remote_debugging_port;
  g_settings.background_color = 0xffffffff;
  if (!SetCefString(&g_settings.browser_subprocess_path, browser_exe) ||
      !SetCefString(&g_settings.log_file, g_options.log_path) ||
      !SetCefString(&g_settings.cache_path, g_options.cache_dir) ||
      !SetCefString(&g_settings.root_cache_path, g_options.data_dir)) {
    return 0;
  }
  memset(&g_browser_settings, 0, sizeof(g_browser_settings));
  g_browser_settings.size = sizeof(g_browser_settings);
  g_browser_settings.javascript = STATE_ENABLED;
  g_browser_settings.webgl = STATE_ENABLED;
  g_browser_settings.local_storage = STATE_ENABLED;
  (void)instance;
  return 1;
}

static void SetCrashKeys(void) {
  cef_string_t key = {0};
  cef_string_t value = {0};
  char cycle[32];
  if (!g_api.crash_reporting_enabled()) {
    LogEvent("crash-reporting-disabled-by-runtime");
    return;
  }
  LogEvent("crash-reporting-enabled app=CEFRendererStress");
  SetCefStringUtf8(&key, "mode");
  SetCefStringUtf8(&value, g_options.page_mode);
  g_api.set_crash_key_value(&key, &value);
  g_api.string_utf16_clear(&key);
  g_api.string_utf16_clear(&value);
  _snprintf(cycle, sizeof(cycle), "%d", g_cycle);
  SetCefStringUtf8(&key, "cycle");
  SetCefStringUtf8(&value, cycle);
  g_api.set_crash_key_value(&key, &value);
  g_api.string_utf16_clear(&key);
  g_api.string_utf16_clear(&value);
}

int main(void) {
  HINSTANCE instance = GetModuleHandleW(NULL);
  int execute_result;
  int exit_code = 0;
  int configure_result;

  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);

  if (!GetExecutableInfo(g_options.exe_dir, ARRAY_LEN(g_options.exe_dir))) {
    return 2;
  }
  SetCurrentDirectoryW(g_options.exe_dir);

  LoadLibraryPath();
  if (!g_api.module) {
    fprintf(stderr,
            "Failed to load libcef.dll (error %lu). Run build.sh first.\r\n",
            (unsigned long)GetLastError());
    return 2;
  }
  if (!LoadCefApi()) {
    FreeLibrary(g_api.module);
    return 2;
  }
  StartCodePageChurn();

  g_main_args.instance = instance;
  g_options.remote_debugging_port = 0;

  InitializeHandlers();
  execute_result = g_api.execute_process(&g_main_args, &g_app, NULL);
  if (execute_result >= 0) {
    FreeLibrary(g_api.module);
    return execute_result;
  }

  configure_result = ConfigurePaths(instance);
  if (configure_result < 0) {
    FreeLibrary(g_api.module);
    return 0;
  }
  if (!configure_result) {
    fprintf(stderr, "Failed to initialize paths/settings.\r\n");
    FreeLibrary(g_api.module);
    return 2;
  }

  g_log_file = OpenLog();
  LogEvent("starting cef-version=108.0.0-2024.05.16.1181471+ge16bef6+chromium-108.0.5359.125");
  LogEvent("mode=%s page_mode=%s rss_mb=%d restart_ms=%u navigation_ms=%u "
           "iterations=%d duration=%u",
           g_options.mode, g_options.page_mode, g_options.rss_mb,
           g_options.restart_ms, g_options.navigation_ms,
           g_options.restart_iterations,
           g_options.duration_seconds);

  g_restart_left = g_options.restart_iterations;
  if (!CreateMainWindow(instance)) {
    fprintf(stderr, "Failed to create host window (error %lu).\r\n",
            (unsigned long)GetLastError());
    exit_code = 2;
    goto cleanup;
  }

  g_api.enable_highdpi_support();
  if (!g_api.initialize(&g_main_args, &g_settings, &g_app, NULL)) {
    fprintf(stderr, "cef_initialize failed.\r\n");
    LogEvent("cef-initialize-failed");
    exit_code = 3;
    goto cleanup;
  }

  SetCrashKeys();
  CreateBrowser();
  if (g_options.duration_seconds > 0) {
    SetTimer(g_main_window, TIMER_DURATION, g_options.duration_seconds * 1000,
             NULL);
  }
  fprintf(stderr, "CEF initialized, running mode=%s\r\n",
          g_options.page_mode);
  g_api.run_message_loop();
  g_api.shutdown();
  if (g_saw_renderer_crash) {
    exit_code = 10;
  }

cleanup:
  LogEvent("stopped exit_code=%d renderer_crash_seen=%d", exit_code,
           g_saw_renderer_crash);
  if (g_log_file) {
    fclose(g_log_file);
    g_log_file = NULL;
  }
  ClearSettingsStrings();
  if (g_api.module) {
    FreeLibrary(g_api.module);
  }
  return exit_code;
}
