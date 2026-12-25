/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#include <cstdint>
#include <string>

namespace blender::dlss5 {

struct Settings {
  float intensity = 1.0f;
  float local_structure = 1.0f;
  float local_tone = 0.5f;
  float skin_structure = -1.0f; /* < 0 uses model default */
  int32_t style = 1;            /* 0 = Standard, 1 = Natural, 2 = Cinematic */
  bool auto_mask = true;
  int32_t preset = 0;           /* 0 = Auto, 1 = Original (Honest Tench), 2 = Optimized FP8, 3+ */
  int32_t mask_blend_mode = -1; /* -1 = runtime default, >= 0 = explicit DLSSNR.MaskBlendMode */
  int32_t passes = 1;           /* 1..16 */
  bool hide_indicator = true;
  float mvec_scale_x = 1.0f;
  float mvec_scale_y = 1.0f;
  float pre_exposure = 1.0f;
};

struct ProcessResult {
  bool ok = false;
  std::string error;
  std::string adapter_name;
};

struct StreamStats {
  bool valid = false;
  bool ok = false;
  int32_t width = 0;
  int32_t height = 0;
  int32_t preset = 0;
  int32_t style = 1;
  int32_t passes = 1;
  int32_t stream_id = 0;
  int32_t active_streams = 1;
  bool has_depth = false;
  bool has_motion = false;
  bool motion_zeroed_by_mblur = false;
  bool gpu_compositor = false;
  double prep_ms = 0.0;
  double dlss_ms = 0.0;
  double post_ms = 0.0;
  double total_ms = 0.0;
  double fps = 0.0;
  uint64_t eval_count = 0;
  std::string adapter_name;
  std::string error;
};

enum class DllStatus {
  Valid = 0,
  Empty = 1,
  NotFound = 2,
};

bool is_platform_supported();

std::string get_dll_path();
void set_dll_path(const std::string &path);
DllStatus check_dll_status();
bool has_valid_dll();

ProcessResult process_frame(const std::string &dlssnr_dll_path,
                            int32_t width,
                            int32_t height,
                            const uint8_t *color_rgba,
                            const float *depth,
                            const float *motion,
                            bool reset_history,
                            int32_t stream,
                            const Settings &settings,
                            uint8_t *out_rgba);

void record_stats(int32_t stream, const StreamStats &stats);
bool get_stats(int32_t stream, StreamStats &r_stats);

void release_stream(int32_t stream);
void shutdown();

}  // namespace blender::dlss5
