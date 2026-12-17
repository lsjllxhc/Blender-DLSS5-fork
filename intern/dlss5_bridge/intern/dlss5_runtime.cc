/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */

#include "dlss5_runtime.hh"
#include "dlss5_bridge.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace blender::dlss5 {

namespace {

constexpr int kMaxTrackedStreams = 4;

struct StreamRuntimeStats {
  StreamStats snapshot;
  std::deque<std::chrono::steady_clock::time_point> eval_times;
};

struct StatsRegistry {
  std::mutex mutex;
  StreamRuntimeStats streams[kMaxTrackedStreams];
  std::string latest_adapter;
};

StatsRegistry &stats_registry()
{
  static StatsRegistry reg;
  return reg;
}

}  // namespace

void record_stats(const int32_t stream, const StreamStats &stats)
{
  const int idx = std::clamp(stream, 0, kMaxTrackedStreams - 1);
  const auto now = std::chrono::steady_clock::now();

  StatsRegistry &reg = stats_registry();
  std::lock_guard<std::mutex> lock(reg.mutex);

  if (!stats.adapter_name.empty()) {
    reg.latest_adapter = stats.adapter_name;
  }

  StreamRuntimeStats &slot = reg.streams[idx];
  const uint64_t prev_count = slot.snapshot.eval_count;
  slot.snapshot = stats;
  slot.snapshot.valid = true;
  slot.snapshot.eval_count = prev_count + 1;
  if (slot.snapshot.adapter_name.empty() && !reg.latest_adapter.empty()) {
    slot.snapshot.adapter_name = reg.latest_adapter;
  }

  while (!slot.eval_times.empty() &&
         std::chrono::duration<double>(now - slot.eval_times.front()).count() > 1.0)
  {
    slot.eval_times.pop_front();
  }
  slot.eval_times.push_back(now);
  while (slot.eval_times.size() > 240) {
    slot.eval_times.pop_front();
  }

  if (slot.eval_times.size() >= 2) {
    const double span =
        std::chrono::duration<double>(slot.eval_times.back() - slot.eval_times.front()).count();
    slot.snapshot.fps = (span > 1e-4) ? (static_cast<double>(slot.eval_times.size() - 1) / span) :
                                        0.0;
  }
  else {
    slot.snapshot.fps = 0.0;
  }
}

bool get_stats(const int32_t stream, StreamStats &r_stats)
{
  const int idx = std::clamp(stream, 0, kMaxTrackedStreams - 1);
  const auto now = std::chrono::steady_clock::now();

  StatsRegistry &reg = stats_registry();
  std::lock_guard<std::mutex> lock(reg.mutex);

  const StreamRuntimeStats &slot = reg.streams[idx];
  if (!slot.snapshot.valid) {
    return false;
  }

  r_stats = slot.snapshot;
  if (slot.eval_times.empty() ||
      std::chrono::duration<double>(now - slot.eval_times.back()).count() > 1.5)
  {
    r_stats.fps = 0.0;
  }
  return true;
}

#ifdef _WIN32

namespace {

using PFN_abi_version = int32_t (*)();
using PFN_init = int32_t (*)(const wchar_t *, const wchar_t *);
using PFN_last_error = const char *(*)();
using PFN_adapter_name = const char *(*)();
using PFN_process = int32_t (*)(const DLSS5B_Frame *, const DLSS5B_Settings *, uint8_t *);
using PFN_release_stream = void (*)(int32_t);
using PFN_shutdown = void (*)();

struct BridgeState {
  std::mutex mutex;
  HMODULE bridge_mod = nullptr;
  PFN_abi_version abi_version = nullptr;
  PFN_init init = nullptr;
  PFN_last_error last_error = nullptr;
  PFN_adapter_name adapter_name = nullptr;
  PFN_process process = nullptr;
  PFN_release_stream release_stream = nullptr;
  PFN_shutdown shutdown = nullptr;
  bool initialized = false;
  bool atexit_registered = false;
  std::wstring loaded_nr_path;
  std::string adapter;
};

BridgeState &state()
{
  static BridgeState s;
  return s;
}

std::wstring utf8_to_wide(const std::string &str)
{
  if (str.empty()) {
    return {};
  }
  const int len = MultiByteToWideChar(
      CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), nullptr, 0);
  if (len <= 0) {
    return {};
  }
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), out.data(), len);
  return out;
}

std::string wide_to_utf8(const std::wstring &wstr)
{
  if (wstr.empty()) {
    return {};
  }
  const int len = WideCharToMultiByte(
      CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), nullptr, 0, nullptr, nullptr);
  if (len <= 0) {
    return {};
  }
  std::string out(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8,
                      0,
                      wstr.c_str(),
                      static_cast<int>(wstr.size()),
                      out.data(),
                      len,
                      nullptr,
                      nullptr);
  return out;
}

std::string trim_path_utf8(std::string s)
{
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '"' || s.front() == '\r' ||
          s.front() == '\n'))
  {
    s.erase(s.begin());
  }
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '"' || s.back() == '\r' ||
          s.back() == '\n'))
  {
    s.pop_back();
  }
  return s;
}

std::wstring normalize_path(const std::wstring &path)
{
  if (path.empty()) {
    return {};
  }
  wchar_t buf[32768];
  const DWORD n = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buf)), buf, nullptr);
  if (n > 0 && n < std::size(buf)) {
    return std::wstring(buf, n);
  }
  return path;
}

std::wstring get_exe_dir()
{
  wchar_t buf[32768];
  const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return {};
  }
  std::wstring path(buf, n);
  const size_t slash = path.find_last_of(L"\\/");
  if (slash != std::wstring::npos) {
    path.resize(slash);
  }
  return path;
}

std::wstring get_data_dir()
{
  wchar_t buf[32768];
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
  std::wstring root;
  if (n > 0 && n < std::size(buf)) {
    root.assign(buf, n);
  }
  else {
    n = GetTempPathW(static_cast<DWORD>(std::size(buf)), buf);
    if (n > 0 && n < std::size(buf)) {
      root.assign(buf, n);
      while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) {
        root.pop_back();
      }
    }
  }
  if (root.empty()) {
    return L"BlenDLSS5";
  }
  std::wstring dir = root + L"\\BlenDLSS5";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

std::wstring get_config_file_path()
{
  return get_data_dir() + L"\\dll_path.txt";
}

struct ConfigState {
  std::mutex mutex;
  bool loaded = false;
  std::string dll_path;
};

ConfigState &config_state()
{
  static ConfigState cs;
  return cs;
}

void ensure_config_loaded(ConfigState &cs)
{
  if (cs.loaded) {
    return;
  }
  cs.loaded = true;
  const std::wstring cfg_path = get_config_file_path();
  FILE *fp = _wfopen(cfg_path.c_str(), L"rb");
  if (!fp) {
    return;
  }
  char buf[4096];
  const size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
  std::fclose(fp);
  buf[n] = '\0';
  std::string raw(buf, n);
  /* Strip optional UTF-8 BOM. */
  if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
      static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF)
  {
    raw.erase(0, 3);
  }
  cs.dll_path = trim_path_utf8(raw);
}

DllStatus resolve_nr_dll_wide(const std::string &utf8_input, std::wstring &r_wide_path)
{
  r_wide_path.clear();
  const std::string clean = trim_path_utf8(utf8_input);
  if (clean.empty()) {
    return DllStatus::Empty;
  }
  std::wstring nr_path = utf8_to_wide(clean);
  if (nr_path.empty()) {
    return DllStatus::NotFound;
  }
  DWORD attrs = GetFileAttributesW(nr_path.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    if (!nr_path.empty() && nr_path.back() != L'\\' && nr_path.back() != L'/') {
      nr_path.push_back(L'\\');
    }
    nr_path += L"nvngx_dlssnr.dll";
    attrs = GetFileAttributesW(nr_path.c_str());
  }
  if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    return DllStatus::NotFound;
  }
  r_wide_path = normalize_path(nr_path);
  return DllStatus::Valid;
}

bool ensure_bridge_loaded(BridgeState &s, std::string &r_error)
{
  if (s.bridge_mod != nullptr) {
    return true;
  }

  std::wstring exe_dir = get_exe_dir();
  if (!exe_dir.empty()) {
    std::wstring candidate = exe_dir + L"\\blendlss5_nvngx.dll";
    s.bridge_mod = LoadLibraryW(candidate.c_str());
  }
  if (s.bridge_mod == nullptr) {
    s.bridge_mod = LoadLibraryW(L"blendlss5_nvngx.dll");
  }
  if (s.bridge_mod == nullptr) {
    r_error = "Could not load blendlss5_nvngx.dll next to blender.exe";
    return false;
  }

  s.abi_version = reinterpret_cast<PFN_abi_version>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_abi_version")));
  s.init = reinterpret_cast<PFN_init>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_init")));
  s.last_error = reinterpret_cast<PFN_last_error>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_last_error")));
  s.adapter_name = reinterpret_cast<PFN_adapter_name>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_adapter_name")));
  s.process = reinterpret_cast<PFN_process>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_process")));
  s.release_stream = reinterpret_cast<PFN_release_stream>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_release_stream")));
  s.shutdown = reinterpret_cast<PFN_shutdown>(
      reinterpret_cast<void *>(GetProcAddress(s.bridge_mod, "dlss5b_shutdown")));

  if (!s.abi_version || !s.init || !s.last_error || !s.adapter_name || !s.process ||
      !s.release_stream || !s.shutdown)
  {
    FreeLibrary(s.bridge_mod);
    s.bridge_mod = nullptr;
    r_error = "blendlss5_nvngx.dll is missing required exports";
    return false;
  }

  if (s.abi_version() != DLSS5B_ABI_VERSION) {
    FreeLibrary(s.bridge_mod);
    s.bridge_mod = nullptr;
    r_error = "blendlss5_nvngx.dll ABI version mismatch";
    return false;
  }

  return true;
}

}  // namespace

bool is_platform_supported()
{
  return true;
}

std::string get_dll_path()
{
  ConfigState &cs = config_state();
  std::lock_guard<std::mutex> lock(cs.mutex);
  ensure_config_loaded(cs);
  return cs.dll_path;
}

void set_dll_path(const std::string &path)
{
  const std::string clean = trim_path_utf8(path);
  {
    ConfigState &cs = config_state();
    std::lock_guard<std::mutex> lock(cs.mutex);
    cs.loaded = true;
    cs.dll_path = clean;
  }
  const std::wstring cfg_path = get_config_file_path();
  FILE *fp = _wfopen(cfg_path.c_str(), L"wb");
  if (fp) {
    if (!clean.empty()) {
      std::fwrite(clean.data(), 1, clean.size(), fp);
    }
    std::fclose(fp);
  }
}

DllStatus check_dll_status()
{
  std::wstring resolved;
  return resolve_nr_dll_wide(get_dll_path(), resolved);
}

bool has_valid_dll()
{
  return check_dll_status() == DllStatus::Valid;
}

ProcessResult process_frame(const std::string &dlssnr_dll_path,
                            const int32_t width,
                            const int32_t height,
                            const uint8_t *color_rgba,
                            const float *depth,
                            const float *motion,
                            const bool reset_history,
                            const int32_t stream,
                            const Settings &settings,
                            uint8_t *out_rgba)
{
  ProcessResult res;
  if (dlssnr_dll_path.empty()) {
    res.error = "Set the path to nvngx_dlssnr.dll on the DLSS 5 node";
    return res;
  }
  if (!color_rgba || !out_rgba || width < 16 || height < 16) {
    res.error = "Image must be at least 16x16 pixels for DLSS 5";
    return res;
  }

  std::wstring nr_path = utf8_to_wide(dlssnr_dll_path);
  if (nr_path.empty()) {
    res.error = "Invalid DLSS 5 DLL path";
    return res;
  }

  /* Strip surrounding whitespace/quotes in case the user pasted a quoted path. */
  while (!nr_path.empty() && (nr_path.front() == L' ' || nr_path.front() == L'"')) {
    nr_path.erase(nr_path.begin());
  }
  while (!nr_path.empty() && (nr_path.back() == L' ' || nr_path.back() == L'"')) {
    nr_path.pop_back();
  }

  DWORD attrs = GetFileAttributesW(nr_path.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    if (!nr_path.empty() && nr_path.back() != L'\\' && nr_path.back() != L'/') {
      nr_path.push_back(L'\\');
    }
    nr_path += L"nvngx_dlssnr.dll";
    attrs = GetFileAttributesW(nr_path.c_str());
  }
  if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    res.error = "nvngx_dlssnr.dll not found at the specified path";
    return res;
  }

  const std::wstring normalized_nr_path = normalize_path(nr_path);

  BridgeState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);

  if (!ensure_bridge_loaded(s, res.error)) {
    return res;
  }

  if (!s.initialized) {
    const std::wstring data_dir = get_data_dir();
    if (s.init(normalized_nr_path.c_str(), data_dir.c_str()) != 0) {
      const char *err = s.last_error ? s.last_error() : nullptr;
      res.error = (err && err[0]) ? err : "DLSS 5 failed to initialize";
      return res;
    }
    s.initialized = true;
    s.loaded_nr_path = normalized_nr_path;
    const char *adapter = s.adapter_name ? s.adapter_name() : nullptr;
    s.adapter = adapter ? adapter : "";
    if (!s.atexit_registered) {
      std::atexit(shutdown);
      s.atexit_registered = true;
    }
  }
  else if (_wcsicmp(s.loaded_nr_path.c_str(), normalized_nr_path.c_str()) != 0) {
    res.error =
        "A different nvngx_dlssnr.dll is already loaded; restart Blender to switch DLL files";
    return res;
  }

  DLSS5B_Frame frame{};
  frame.width = width;
  frame.height = height;
  frame.color = color_rgba;
  frame.depth = depth;
  frame.motion = motion;
  frame.reset = reset_history ? 1 : 0;
  frame.stream = stream;
  frame.passes = std::clamp(settings.passes, 1, DLSS5B_MAX_PASSES);
  frame.hide_indicator = settings.hide_indicator ? 1 : 0;
  frame.mvec_scale_x = settings.mvec_scale_x;
  frame.mvec_scale_y = settings.mvec_scale_y;
  frame.pre_exposure = settings.pre_exposure;

  DLSS5B_Settings st{};
  st.intensity = settings.intensity;
  st.local_structure = settings.local_structure;
  st.local_tone = settings.local_tone;
  st.skin_structure = settings.skin_structure;
  st.style = std::clamp(settings.style, 0, 2);
  st.auto_mask = settings.auto_mask ? 1 : 0;
  st.preset = std::max(0, settings.preset);
  st.mask_blend_mode = settings.mask_blend_mode;

  if (s.process(&frame, &st, out_rgba) != 0) {
    const char *err = s.last_error ? s.last_error() : nullptr;
    res.error = (err && err[0]) ? err : "DLSS 5 evaluation failed";
    return res;
  }

  const size_t pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
  for (size_t i = 0; i < pixel_count; ++i) {
    out_rgba[i * 4 + 3] = color_rgba[i * 4 + 3];
  }

  res.ok = true;
  res.adapter_name = s.adapter;
  return res;
}

void release_stream(const int32_t stream)
{
  BridgeState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (s.initialized && s.release_stream) {
    s.release_stream(stream);
  }
}

void shutdown()
{
  BridgeState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (s.initialized && s.shutdown) {
    s.shutdown();
    s.initialized = false;
  }
}

#else

bool is_platform_supported()
{
  return false;
}

std::string get_dll_path()
{
  return {};
}

void set_dll_path(const std::string & /*path*/) {}

DllStatus check_dll_status()
{
  return DllStatus::Empty;
}

bool has_valid_dll()
{
  return false;
}

ProcessResult process_frame(const std::string & /*dlssnr_dll_path*/,
                            int32_t /*width*/,
                            int32_t /*height*/,
                            const uint8_t * /*color_rgba*/,
                            const float * /*depth*/,
                            const float * /*motion*/,
                            bool /*reset_history*/,
                            int32_t /*stream*/,
                            const Settings & /*settings*/,
                            uint8_t * /*out_rgba*/)
{
  ProcessResult res;
  res.error = "NVIDIA DLSS 5 is only supported on Windows";
  return res;
}

void release_stream(int32_t /*stream*/) {}

void shutdown() {}

#endif

}  // namespace blender::dlss5
