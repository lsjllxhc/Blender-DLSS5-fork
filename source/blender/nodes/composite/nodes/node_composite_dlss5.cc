/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "BLI_compute_context.hh"
#include "BLI_index_range.hh"
#include "BLI_listbase.hh"
#include "BLI_math_base.hh"
#include "BLI_math_half.hh"
#include "BLI_math_vector.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_memory_utils.hh"
#include "BLI_path_utils.hh"
#include "BLI_string.hh"
#include "BLI_task.hh"

#include "BLT_lang.hh"
#include "BLT_translation.hh"

#include "MEM_guardedalloc.h"

#include "DNA_camera_types.h"
#include "DNA_node_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"

#include "BKE_context.hh"
#include "BKE_global.hh"
#include "BKE_main.hh"
#include "BKE_scene.hh"

#include "RNA_access.hh"

#include "GPU_state.hh"
#include "GPU_texture.hh"

#include "IMB_colormanagement.hh"

#include "UI_interface_layout.hh"
#include "UI_resources.hh"

#include "COM_node_operation.hh"
#include "COM_result.hh"
#include "COM_utilities.hh"

#include "dlss5_runtime.hh"

#include "node_composite_util.hh"

namespace blender::nodes::node_composite_dlss5_cc {

NODE_STORAGE_FUNCS(NodeDLSS5)

static const EnumPropertyItem preset_items[] = {
    {CMP_NODE_DLSS5_PRESET_AUTO,
     "AUTO",
     0,
     N_("Automatic"),
     N_("Runtime default model (maps to Optimized FP8 in 310.9+)")},
    {CMP_NODE_DLSS5_PRESET_ORIGINAL,
     "ORIGINAL",
     0,
     N_("Original (Honest Tench)"),
     N_("Full-size original neural rendering model")},
    {CMP_NODE_DLSS5_PRESET_OPTIMIZED,
     "OPTIMIZED",
     0,
     N_("Optimized (FP8)"),
     N_("Smaller, faster FP8 model (Crazy Cuckoo Small FP8, requires 310.9+)")},
    {CMP_NODE_DLSS5_PRESET_3,
     "PRESET_3",
     0,
     N_("Preset 3"),
     N_("Experimental / reserved model preset #3")},
    {0, nullptr, 0, nullptr, nullptr},
};

static const EnumPropertyItem style_items[] = {
    {CMP_NODE_DLSS5_STYLE_STANDARD,
     "STANDARD",
     0,
     N_("Standard"),
     N_("DLSS 5 default look")},
    {CMP_NODE_DLSS5_STYLE_NATURAL,
     "NATURAL",
     0,
     N_("Natural"),
     N_("Softer, closer to the original")},
    {CMP_NODE_DLSS5_STYLE_CINEMATIC,
     "CINEMATIC",
     0,
     N_("Cinematic"),
     N_("Stronger contrast and grading")},
    {0, nullptr, 0, nullptr, nullptr},
};

static const EnumPropertyItem mask_blend_mode_items[] = {
    {0, "AUTO", 0, N_("Auto"), N_("Leave DLSSNR.MaskBlendMode unset (runtime default)")},
    {1, "MODE_0", 0, N_("Mode 0"), N_("Explicit DLSSNR.MaskBlendMode = 0 (310.9+)")},
    {2, "MODE_1", 0, N_("Mode 1"), N_("Explicit DLSSNR.MaskBlendMode = 1 (310.9+)")},
    {3, "MODE_2", 0, N_("Mode 2"), N_("Explicit DLSSNR.MaskBlendMode = 2 (310.9+)")},
    {4, "MODE_3", 0, N_("Mode 3"), N_("Explicit DLSSNR.MaskBlendMode = 3 (310.9+)")},
    {0, nullptr, 0, nullptr, nullptr},
};

static void node_declare(NodeDeclarationBuilder &b)
{
  b.use_custom_socket_order();
  b.allow_any_socket_order();

  b.add_input<decl::Color>("Image"_ustr)
      .default_value({1.0f, 1.0f, 1.0f, 1.0f})
      .hide_value()
      .structure_type(StructureType::Dynamic);
  b.add_output<decl::Color>("Image"_ustr)
      .structure_type(StructureType::Dynamic)
      .align_with_previous();

  b.add_default_layout();

  b.add_input<decl::Float>("Depth"_ustr)
      .default_value(0.0f)
      .hide_value()
      .structure_type(StructureType::Dynamic)
      .description("Optional: Render Layers Depth (Z) pass, helps DLSS 5 understand the scene");
  b.add_input<decl::Vector>("Motion"_ustr)
      .dimensions(4)
      .default_value({0.0f, 0.0f, 0.0f, 0.0f})
      .hide_value()
      .structure_type(StructureType::Dynamic)
      .description("Optional: Render Layers Vector pass, keeps animations temporally stable");
  b.add_input<decl::Float>("Mask"_ustr)
      .default_value(1.0f)
      .min(0.0f)
      .max(1.0f)
      .subtype(PROP_FACTOR)
      .structure_type(StructureType::Dynamic)
      .description("Blend factor or image mask controlling where DLSS 5 is applied");

  b.add_input<decl::Menu>("Preset"_ustr)
      .default_value(MenuValue(CMP_NODE_DLSS5_PRESET_AUTO))
      .static_items(preset_items)
      .optional_label()
      .description("Neural network weights inside nvngx_dlssnr.dll (DLSSNR.Hint.Render.Preset)");
  b.add_input<decl::Menu>("Style"_ustr)
      .default_value(MenuValue(CMP_NODE_DLSS5_STYLE_NATURAL))
      .static_items(style_items)
      .optional_label()
      .description("DLSS 5 neural rendering style");

  b.add_input<decl::Float>("Intensity"_ustr)
      .default_value(1.0f)
      .min(0.0f)
      .max(2.0f)
      .subtype(PROP_FACTOR)
      .description("Overall strength of DLSS 5");
  b.add_input<decl::Float>("Local Structure"_ustr)
      .default_value(1.0f)
      .min(0.0f)
      .max(2.0f)
      .subtype(PROP_FACTOR)
      .description("Fine detail: contact shadows, micro-occlusion, and texture (up to 2.0+)");
  b.add_input<decl::Float>("Local Tone"_ustr)
      .default_value(0.5f)
      .min(0.0f)
      .max(2.0f)
      .subtype(PROP_FACTOR)
      .description("Large-scale lighting and tone mapping strength (up to 2.0+)");
  b.add_input<decl::Int>("Model Passes"_ustr)
      .default_value(1)
      .min(1)
      .max(16)
      .description("How many times DLSS 5 runs over its own output (1 to 16)");

  PanelDeclarationBuilder &skin_panel =
      b.add_panel("Custom Skin Detail"_ustr).default_closed(true);
  skin_panel.add_input<decl::Bool>("Custom Skin Detail"_ustr)
      .default_value(false)
      .panel_toggle()
      .description("Override DLSS 5's automatic skin structure strength (requires Auto Mask)");
  skin_panel.add_input<decl::Float>("Skin Detail"_ustr)
      .default_value(0.5f)
      .min(0.0f)
      .max(2.0f)
      .subtype(PROP_FACTOR)
      .description("Skin and pore structure strength when Custom Skin Detail is enabled");

  PanelDeclarationBuilder &temporal_panel = b.add_panel("Temporal"_ustr).default_closed(true);
  temporal_panel.add_input<decl::Bool>("Temporal History"_ustr)
      .default_value(true)
      .description("Keep DLSS 5 temporal history across consecutive frames");
  temporal_panel.add_input<decl::Bool>("Reset History"_ustr)
      .default_value(false)
      .description("Force-reset temporal history on this evaluation");
  temporal_panel.add_input<decl::Int>("Warmup Frames"_ustr)
      .default_value(0)
      .min(0)
      .max(16)
      .description("Extra priming passes on the first frame / after a cut so temporal state settles");
  temporal_panel.add_input<decl::Float>("Scene Cut Threshold"_ustr)
      .default_value(0.0f)
      .min(0.0f)
      .max(1.0f)
      .subtype(PROP_FACTOR)
      .description(
          "Reset temporal history automatically if mean luminance jumps above this threshold "
          "(0 disables)");
  temporal_panel.add_input<decl::Bool>("Invert Motion"_ustr)
      .default_value(false)
      .description("Flip the direction of Blender's Vector pass before handing it to DLSS 5");
  temporal_panel.add_input<decl::Float>("Motion Scale"_ustr)
      .default_value(1.0f)
      .min(0.0f)
      .max(4.0f)
      .description("Scale multiplier for DLSSNR.MVecScaleX/Y");

  PanelDeclarationBuilder &advanced_panel = b.add_panel("Advanced"_ustr).default_closed(true);
  advanced_panel.add_input<decl::Bool>("Auto Mask"_ustr)
      .default_value(true)
      .description("Let DLSS 5 automatically detect people, skin, and sky");
  advanced_panel.add_input<decl::Menu>("Mask Blend Mode"_ustr)
      .default_value(MenuValue(0))
      .static_items(mask_blend_mode_items)
      .description("Optional DLSSNR.MaskBlendMode override (supported in 310.9+)");
  advanced_panel.add_input<decl::Bool>("Preserve HDR"_ustr)
      .default_value(true)
      .description(
          "Map only the DLSS 5 delta back to scene-linear space so HDR highlights above the "
          "display range survive for downstream nodes such as Glare");
  advanced_panel.add_input<decl::Float>("Color Strength"_ustr)
      .default_value(1.0f)
      .min(0.0f)
      .max(1.0f)
      .subtype(PROP_FACTOR)
      .description(
          "0 keeps original hue/color and applies only DLSS 5 lighting & structure; 1 applies "
          "full DLSS 5 color");
  advanced_panel.add_input<decl::Float>("Max Brighten Ratio"_ustr)
      .default_value(0.0f)
      .min(0.0f)
      .max(10.0f)
      .description(
          "Cap how many times brighter a pixel may become relative to the original (0 = "
          "unlimited, e.g. 2.0 guards against fireflies)");
  advanced_panel.add_input<decl::Float>("Pre-Exposure"_ustr)
      .default_value(1.0f)
      .min(0.01f)
      .max(10.0f)
      .description("DLSS.Pre.Exposure value passed to NGX");
  advanced_panel.add_input<decl::Bool>("Hide Indicator"_ustr)
      .default_value(true)
      .description(
          "Pad the evaluation buffer so NVIDIA's on-screen debug indicator stays outside the "
          "returned image");
}

static void node_init(bNodeTree * /*ntree*/, bNode *node)
{
  NodeDLSS5 *storage = MEM_new<NodeDLSS5>(__func__);
  node->storage = storage;
}

static bool is_zh_ui()
{
  if (!BLT_translate_iface()) {
    return false;
  }
  const char *lang = BLT_lang_get();
  return lang != nullptr && STRPREFIX(lang, "zh");
}

static void node_draw_buttons(ui::Layout &layout, bContext *C, PointerRNA *ptr)
{
  const bool zh = is_zh_ui();
  if (!dlss5::is_platform_supported()) {
    layout.label(RPT_("Disabled. DLSS 5 requires Windows"), ICON_STATUS_ERROR);
    return;
  }
  const dlss5::DllStatus st = dlss5::check_dll_status();
  if (st != dlss5::DllStatus::Valid) {
    if (st == dlss5::DllStatus::Empty) {
      layout.label(zh ? "无 DLSS（未在偏好设置指定 DLL）" : "No DLSS (Set DLL in Preferences)",
                   ICON_STATUS_WARNING);
    }
    else {
      layout.label(zh ? "无 DLSS（找不到指定的 DLL）" : "No DLSS (DLL file not found)",
                   ICON_STATUS_WARNING);
    }
  }
  if (C != nullptr && ptr != nullptr && ptr->data != nullptr) {
    const Scene *scene = CTX_data_scene(C);
    const bNode *node = ptr->data_as<bNode>();
    if (scene != nullptr && node != nullptr && (scene->r.mode & R_MBLUR) != 0) {
      for (const bNodeSocket &sock : node->inputs) {
        if (STREQ(sock.identifier, "Motion") && sock.link != nullptr &&
            (sock.link->flag & NODE_LINK_MUTED) == 0)
        {
          layout.label(zh ? "注意：开启运动模糊会清空 Vector 通道" :
                            "Warning: Motion Blur zeroes Vector pass",
                       ICON_STATUS_WARNING);
          break;
        }
      }
    }
  }
}

using namespace blender::compositor;

namespace {

constexpr int kMaxRenderStreams = 16;
constexpr int kMaxViewportStreams = 8;

struct StreamKey {
  uint8_t is_viewport = 0;
  uint32_t scene_uid = 0;
  int32_t node_id = 0;
  uint64_t ctx_v1 = 0;
  uint64_t ctx_v2 = 0;
  std::string view_name;

  bool operator<(const StreamKey &o) const
  {
    return std::tie(is_viewport, scene_uid, node_id, ctx_v1, ctx_v2, view_name) <
           std::tie(o.is_viewport, o.scene_uid, o.node_id, o.ctx_v1, o.ctx_v2, o.view_name);
  }

  bool operator==(const StreamKey &o) const
  {
    return std::tie(is_viewport, scene_uid, node_id, ctx_v1, ctx_v2, view_name) ==
           std::tie(o.is_viewport, o.scene_uid, o.node_id, o.ctx_v1, o.ctx_v2, o.view_name);
  }
};

struct StreamHistory {
  bool valid = false;
  int frame = 0;
  int width = 0;
  int height = 0;
  int preset = -1;
  int style = -1;
  float mean_luma = -1.0f;
  std::string dll_path;
};

struct StreamEntry {
  int32_t stream_id = 0;
  uint64_t last_used_seq = 0;
  StreamHistory history;
};

struct StreamManager {
  std::mutex mutex;
  std::map<StreamKey, StreamEntry> entries;
  int32_t next_stream_id = 1;
  uint64_t use_seq = 0;
};

StreamManager &stream_manager()
{
  static StreamManager manager;
  return manager;
}

/* 64-byte aligned, uninitialized POD scratch buffer reused across frames to avoid
 * ~200 MB/frame std::vector zero-init allocations and OS page-fault churn. */
template<typename T> struct RawPodBuffer {
  T *ptr = nullptr;
  size_t cap = 0;

  RawPodBuffer() = default;
  RawPodBuffer(const RawPodBuffer &) = delete;
  RawPodBuffer &operator=(const RawPodBuffer &) = delete;

  ~RawPodBuffer()
  {
    if (ptr != nullptr) {
      ::operator delete(ptr, std::align_val_t(64));
    }
  }

  T *ensure(const size_t count)
  {
    const bool oversize = (count > 0 && cap > count * 4 && cap * sizeof(T) > (64ULL << 20));
    if (count > cap || oversize) {
      if (ptr != nullptr) {
        ::operator delete(ptr, std::align_val_t(64));
        ptr = nullptr;
        cap = 0;
      }
      if (count > 0) {
        ptr = static_cast<T *>(::operator new(count * sizeof(T), std::align_val_t(64)));
        cap = count;
      }
    }
    return ptr;
  }
};

struct StreamScratch {
  std::mutex mutex;
  RawPodBuffer<uint8_t> disp_in_u8;
  RawPodBuffer<uint8_t> disp_out_u8;
  RawPodBuffer<float> depth_buf;
  RawPodBuffer<float> motion_buf;

  /* Native-precision GPU readback/upload buffers (bypassing 40 MB CPU Result copies). */
  RawPodBuffer<uint16_t> color_f16;
  RawPodBuffer<float> color_f32;
  RawPodBuffer<uint16_t> out_f16;
  RawPodBuffer<float> out_f32;
  RawPodBuffer<uint16_t> depth_raw_f16;
  RawPodBuffer<float> depth_raw_f32;
  RawPodBuffer<uint16_t> motion_raw_f16;
  RawPodBuffer<float> motion_raw_f32;
  RawPodBuffer<uint16_t> mask_raw_f16;
  RawPodBuffer<float> mask_raw_f32;
};

StreamScratch &stream_scratch(const int stream)
{
  static StreamScratch scratches[2];
  return scratches[(stream == 1) ? 1 : 0];
}

bool profile_logging_enabled()
{
  static const bool enabled = []() {
    const char *env = std::getenv("BLENDLSS5_PROFILE");
    return env != nullptr && env[0] != '\0' && env[0] != '0';
  }();
  return enabled;
}

inline float sanitize_linear(const float v)
{
  if (std::isnan(v)) {
    return 0.0f;
  }
  if (std::isinf(v)) {
    return v > 0.0f ? 1e4f : 0.0f;
  }
  return v;
}

inline float sanitize_finite(const float v)
{
  return std::isfinite(v) ? v : 0.0f;
}

inline float sanitize_finite_nonneg(const float v)
{
  return std::isfinite(v) ? std::max(v, 0.0f) : 0.0f;
}

inline float sanitize_alpha(const float a)
{
  return std::isfinite(a) ? a : 1.0f;
}

inline float sanitize_mask(const float m)
{
  return std::isfinite(m) ? std::clamp(m, 0.0f, 1.0f) : 0.0f;
}

inline uint8_t float_to_u8(const float v)
{
  const float clamped = std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f);
  return static_cast<uint8_t>(clamped);
}

struct PrepReduce {
  double luma_acc = 0.0;
  bool motion_nonzero = false;
};

}  // namespace

class DLSS5Operation : public NodeOperation {
 public:
  using NodeOperation::NodeOperation;

  void execute() override
  {
    const Result &input_image = this->get_input("Image");
    Result &output_image = this->get_result("Image");

    if (!dlss5::is_platform_supported()) {
      this->add_warning(nodes::NodeWarningType::Error, "DLSS 5 is only supported on Windows");
      output_image.share_data(input_image);
      return;
    }

    if (input_image.is_single_value()) {
      output_image.share_data(input_image);
      return;
    }

    const Result &input_mask = this->get_input("Mask");
    const bool mask_is_scalar = input_mask.is_single_value();
    const float scalar_mask =
        mask_is_scalar ? sanitize_mask(input_mask.get_single_value<float>()) : 1.0f;
    if (mask_is_scalar && scalar_mask <= 0.0f) {
      output_image.share_data(input_image);
      return;
    }

    const Domain domain = input_image.domain();
    const int2 size = domain.data_size;
    const bool is_viewport = this->context().is_viewport();
    const int hud_slot = is_viewport ? 1 : 0;
    const bool use_gpu = this->context().use_gpu();

    /* Yield the GPU and bridge mutex completely to active F12 / Ctrl+F12 renders so the
     * 3D Viewport realtime compositor never contends with final animation rendering. */
    if (is_viewport && G.is_rendering) {
      output_image.share_data(input_image);
      return;
    }

    const auto t_start = std::chrono::steady_clock::now();
    const auto ms_between = [](const std::chrono::steady_clock::time_point a,
                               const std::chrono::steady_clock::time_point b) -> double {
      return std::chrono::duration<double, std::milli>(b - a).count();
    };

    if (size.x < 16 || size.y < 16) {
      this->add_warning(nodes::NodeWarningType::Warning,
                        "DLSS 5 requires an image at least 16x16 pixels");
      output_image.share_data(input_image);
      return;
    }

    std::string configured_dll = dlss5::get_dll_path();
    if (configured_dll.empty()) {
      const NodeDLSS5 &storage = node_storage(this->node());
      if (storage.dll_path[0] != '\0') {
        char legacy_abs[FILE_MAX];
        STRNCPY(legacy_abs, storage.dll_path);
        BLI_path_abs(legacy_abs, BKE_main_blendfile_path(&this->context().get_main()));
        configured_dll = legacy_abs;
        dlss5::set_dll_path(configured_dll);
      }
    }

    const dlss5::DllStatus dll_status = dlss5::check_dll_status();
    if (dll_status != dlss5::DllStatus::Valid) {
      const bool zh = is_zh_ui();
      const char *short_msg = (dll_status == dlss5::DllStatus::Empty) ?
                                  (zh ? "无 DLSS（未在偏好设置指定 DLL）" :
                                        "No DLSS (DLL not set in Preferences)") :
                                  (zh ? "无 DLSS（找不到指定的 DLL 文件）" :
                                        "No DLSS (DLL file not found)");
      const char *node_warn = (dll_status == dlss5::DllStatus::Empty) ?
                                  (zh ? "无 DLSS：请在 偏好设置 > 系统 或 文件路径 中指定 nvngx_dlssnr.dll" :
                                        "No DLSS: Set nvngx_dlssnr.dll path in Preferences > System or File Paths") :
                                  (zh ? "无 DLSS：偏好设置中指定的 nvngx_dlssnr.dll 不存在" :
                                        "No DLSS: nvngx_dlssnr.dll not found at the path configured in Preferences");

      dlss5::StreamStats err_stats;
      err_stats.ok = false;
      err_stats.width = size.x;
      err_stats.height = size.y;
      err_stats.gpu_compositor = use_gpu;
      err_stats.error = short_msg;
      dlss5::record_stats(hud_slot, err_stats);

      this->add_warning(nodes::NodeWarningType::Warning, node_warn);
      output_image.share_data(input_image);
      return;
    }

    char abs_dll_path[FILE_MAX];
    STRNCPY(abs_dll_path, configured_dll.c_str());

    /* Read all DLSS 5 node parameters upfront so preparation and reduction fuse into one pass. */
    const bool use_skin = this->get_input("Custom Skin Detail").get_single_value_default<bool>();
    const float motion_scale = this->get_input("Motion Scale").get_single_value_default<float>();
    const int mask_blend_menu =
        this->get_input("Mask Blend Mode").get_single_value_default<MenuValue>().value;

    dlss5::Settings dlss_settings;
    dlss_settings.intensity = this->get_input("Intensity").get_single_value_default<float>();
    dlss_settings.local_structure =
        this->get_input("Local Structure").get_single_value_default<float>();
    dlss_settings.local_tone = this->get_input("Local Tone").get_single_value_default<float>();
    dlss_settings.preset =
        this->get_input("Preset").get_single_value_default<MenuValue>().value;
    dlss_settings.style =
        this->get_input("Style").get_single_value_default<MenuValue>().value;
    dlss_settings.passes = std::clamp(
        this->get_input("Model Passes").get_single_value_default<int>(), 1, 16);
    dlss_settings.skin_structure =
        use_skin ? this->get_input("Skin Detail").get_single_value_default<float>() : -1.0f;
    dlss_settings.auto_mask = this->get_input("Auto Mask").get_single_value_default<bool>();
    dlss_settings.mask_blend_mode = (mask_blend_menu > 0) ? (mask_blend_menu - 1) : -1;
    dlss_settings.hide_indicator =
        this->get_input("Hide Indicator").get_single_value_default<bool>();
    dlss_settings.mvec_scale_x = motion_scale;
    dlss_settings.mvec_scale_y = motion_scale;
    dlss_settings.pre_exposure =
        std::max(this->get_input("Pre-Exposure").get_single_value_default<float>(), 1e-4f);

    const bool use_temporal =
        this->get_input("Temporal History").get_single_value_default<bool>();
    const bool force_reset = this->get_input("Reset History").get_single_value_default<bool>();
    const int warmup_frames = std::clamp(
        this->get_input("Warmup Frames").get_single_value_default<int>(), 0, 16);
    const float cut_threshold =
        this->get_input("Scene Cut Threshold").get_single_value_default<float>();

    const bool preserve_hdr = this->get_input("Preserve HDR").get_single_value_default<bool>();
    const float color_strength =
        std::clamp(this->get_input("Color Strength").get_single_value_default<float>(), 0.0f, 1.0f);
    const float max_brighten_ratio =
        std::max(this->get_input("Max Brighten Ratio").get_single_value_default<float>(), 0.0f);

    const Result &input_depth = this->get_input("Depth");
    const Result &input_motion = this->get_input("Motion");
    const bool has_mask_image = !mask_is_scalar && input_mask.domain().data_size == size;
    const bool has_depth = !input_depth.is_single_value() && input_depth.domain().data_size == size;
    const bool has_motion = !input_motion.is_single_value() &&
                            input_motion.domain().data_size == size;

    const size_t pixel_count = static_cast<size_t>(size.x) * static_cast<size_t>(size.y);

    StreamScratch &scratch = stream_scratch(hud_slot);
    std::unique_lock<std::mutex> scratch_lock(scratch.mutex);

    /* Fallback CPU Results are allocated only if an external GPU texture has an unusual format. */
    Result fallback_image = this->context().create_result(input_image.type());
    Result fallback_depth = this->context().create_result(ResultType::Float);
    Result fallback_motion = this->context().create_result(ResultType::Float4);
    Result fallback_mask = this->context().create_result(ResultType::Float);
    BLI_SCOPED_DEFER([&]() {
      fallback_image.release();
      fallback_depth.release();
      fallback_motion.release();
      fallback_mask.release();
    });

    const float *src_color_f32 = nullptr;
    const uint16_t *src_color_f16 = nullptr;
    const float *src_depth_f32 = nullptr;
    const uint16_t *src_depth_f16 = nullptr;
    const float *src_motion_f32 = nullptr;
    const uint16_t *src_motion_f16 = nullptr;
    const float *src_mask_f32 = nullptr;
    const uint16_t *src_mask_f16 = nullptr;

    if (use_gpu) {
      GPU_memory_barrier(GPU_BARRIER_TEXTURE_UPDATE);

      {
        gpu::Texture *tex = input_image.gpu_texture();
        const gpu::TextureFormat fmt = GPU_texture_format(tex);
        if (fmt == gpu::TextureFormat::SFLOAT_16_16_16_16) {
          uint16_t *buf = scratch.color_f16.ensure(pixel_count * 4);
          GPU_texture_read(tex, GPU_DATA_HALF_FLOAT, 0, buf);
          src_color_f16 = buf;
        }
        else if (fmt == gpu::TextureFormat::SFLOAT_32_32_32_32) {
          float *buf = scratch.color_f32.ensure(pixel_count * 4);
          GPU_texture_read(tex, GPU_DATA_FLOAT, 0, buf);
          src_color_f32 = buf;
        }
        else {
          Result downloaded = input_image.download_to_cpu();
          fallback_image.share_data(downloaded);
          downloaded.release();
          src_color_f32 = static_cast<const float *>(fallback_image.cpu_data().data());
        }
      }

      if (has_mask_image) {
        gpu::Texture *tex = input_mask.gpu_texture();
        const gpu::TextureFormat fmt = GPU_texture_format(tex);
        if (fmt == gpu::TextureFormat::SFLOAT_16) {
          uint16_t *buf = scratch.mask_raw_f16.ensure(pixel_count);
          GPU_texture_read(tex, GPU_DATA_HALF_FLOAT, 0, buf);
          src_mask_f16 = buf;
        }
        else if (fmt == gpu::TextureFormat::SFLOAT_32) {
          float *buf = scratch.mask_raw_f32.ensure(pixel_count);
          GPU_texture_read(tex, GPU_DATA_FLOAT, 0, buf);
          src_mask_f32 = buf;
        }
        else {
          Result downloaded = input_mask.download_to_cpu();
          fallback_mask.share_data(downloaded);
          downloaded.release();
          src_mask_f32 = static_cast<const float *>(fallback_mask.cpu_data().data());
        }
      }

      if (has_depth) {
        gpu::Texture *tex = input_depth.gpu_texture();
        const gpu::TextureFormat fmt = GPU_texture_format(tex);
        if (fmt == gpu::TextureFormat::SFLOAT_16) {
          uint16_t *buf = scratch.depth_raw_f16.ensure(pixel_count);
          GPU_texture_read(tex, GPU_DATA_HALF_FLOAT, 0, buf);
          src_depth_f16 = buf;
        }
        else if (fmt == gpu::TextureFormat::SFLOAT_32) {
          float *buf = scratch.depth_raw_f32.ensure(pixel_count);
          GPU_texture_read(tex, GPU_DATA_FLOAT, 0, buf);
          src_depth_f32 = buf;
        }
        else {
          Result downloaded = input_depth.download_to_cpu();
          fallback_depth.share_data(downloaded);
          downloaded.release();
          src_depth_f32 = static_cast<const float *>(fallback_depth.cpu_data().data());
        }
      }

      if (has_motion) {
        gpu::Texture *tex = input_motion.gpu_texture();
        const gpu::TextureFormat fmt = GPU_texture_format(tex);
        if (fmt == gpu::TextureFormat::SFLOAT_16_16_16_16) {
          uint16_t *buf = scratch.motion_raw_f16.ensure(pixel_count * 4);
          GPU_texture_read(tex, GPU_DATA_HALF_FLOAT, 0, buf);
          src_motion_f16 = buf;
        }
        else if (fmt == gpu::TextureFormat::SFLOAT_32_32_32_32) {
          float *buf = scratch.motion_raw_f32.ensure(pixel_count * 4);
          GPU_texture_read(tex, GPU_DATA_FLOAT, 0, buf);
          src_motion_f32 = buf;
        }
        else {
          Result downloaded = input_motion.download_to_cpu();
          fallback_motion.share_data(downloaded);
          downloaded.release();
          src_motion_f32 = static_cast<const float *>(fallback_motion.cpu_data().data());
        }
      }
    }
    else {
      src_color_f32 = static_cast<const float *>(input_image.cpu_data().data());
      if (has_mask_image) {
        src_mask_f32 = static_cast<const float *>(input_mask.cpu_data().data());
      }
      if (has_depth) {
        src_depth_f32 = static_cast<const float *>(input_depth.cpu_data().data());
      }
      if (has_motion) {
        src_motion_f32 = static_cast<const float *>(input_motion.cpu_data().data());
      }
    }

    float near_clip = 0.1f;
    float far_clip = 1000.0f;
    if (has_depth) {
      const Camera *camera = this->get_camera();
      if (camera != nullptr) {
        near_clip = std::max(camera->clip_start, 1e-4f);
        far_clip = std::max(camera->clip_end, near_clip + 1e-3f);
      }
    }

    const bool invert_motion = has_motion ?
                                   this->get_input("Invert Motion").get_single_value_default<bool>() :
                                   false;
    const float motion_sign = invert_motion ? -1.0f : 1.0f;

    /* Convert scene-linear input to display-referred RGBA8 using the scene's OCIO view transform,
     * fused across L1/L2-resident scanline strips on all CPU threads. */
    const Scene &scene = this->context().get_scene();
    ColormanageProcessor fwd_processor = ColormanageProcessor::display_processor_new(
        &scene.view_settings, &scene.display_settings, DISPLAY_SPACE_IMAGE_OUTPUT, false);
    ColormanageProcessor inv_processor = ColormanageProcessor::display_processor_new(
        &scene.view_settings, &scene.display_settings, DISPLAY_SPACE_IMAGE_OUTPUT, true);
    const bool fwd_noop = fwd_processor.is_noop();
    const bool inv_noop = inv_processor.is_noop();

    uint8_t *disp_in_u8 = scratch.disp_in_u8.ensure(pixel_count * 4);
    uint8_t *disp_out_u8 = scratch.disp_out_u8.ensure(pixel_count * 4);
    float *depth_ptr = has_depth ? scratch.depth_buf.ensure(pixel_count) : nullptr;
    float *motion_ptr = has_motion ? scratch.motion_buf.ensure(pixel_count * 2) : nullptr;

    const bool need_luma = (cut_threshold > 0.0f);
    const int w = size.x;
    const int64_t strip_grain = std::max<int64_t>(1, std::min<int64_t>(8, size.y));

    const PrepReduce prep = threading::parallel_reduce(
        IndexRange(size.y),
        strip_grain,
        PrepReduce{},
        [&](const IndexRange y_range, PrepReduce acc) -> PrepReduce {
          std::vector<float> row_work(static_cast<size_t>(w) * 4);
          std::vector<float> row_src;
          if (src_color_f16 != nullptr) {
            row_src.resize(static_cast<size_t>(w) * 4);
          }
          std::vector<float> row_dep;
          if (has_depth && src_depth_f16 != nullptr) {
            row_dep.resize(static_cast<size_t>(w));
          }
          std::vector<float> row_mot;
          if (has_motion && src_motion_f16 != nullptr) {
            row_mot.resize(static_cast<size_t>(w) * 4);
          }

          for (const int64_t y : y_range) {
            const size_t row_px = static_cast<size_t>(y) * static_cast<size_t>(w);

            const float *lin_row = nullptr;
            if (src_color_f32 != nullptr) {
              lin_row = src_color_f32 + row_px * 4;
            }
            else {
              math::half_to_float_array(
                  src_color_f16 + row_px * 4, row_src.data(), static_cast<size_t>(w) * 4);
              lin_row = row_src.data();
            }

            for (int x = 0; x < w; ++x) {
              const size_t i = static_cast<size_t>(x) * 4;
              row_work[i + 0] = sanitize_linear(lin_row[i + 0]);
              row_work[i + 1] = sanitize_linear(lin_row[i + 1]);
              row_work[i + 2] = sanitize_linear(lin_row[i + 2]);
              row_work[i + 3] = 1.0f;
            }

            if (!fwd_noop) {
              fwd_processor.apply(row_work.data(), w, 1, 4, false);
            }

            uint8_t *u8_row = disp_in_u8 + row_px * 4;
            if (need_luma) {
              uint64_t sum_r = 0;
              uint64_t sum_g = 0;
              uint64_t sum_b = 0;
              for (int x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(x) * 4;
                const uint8_t r8 = float_to_u8(row_work[i + 0]);
                const uint8_t g8 = float_to_u8(row_work[i + 1]);
                const uint8_t b8 = float_to_u8(row_work[i + 2]);
                u8_row[i + 0] = r8;
                u8_row[i + 1] = g8;
                u8_row[i + 2] = b8;
                u8_row[i + 3] = 255;
                sum_r += r8;
                sum_g += g8;
                sum_b += b8;
              }
              acc.luma_acc += 0.2126 * static_cast<double>(sum_r) +
                              0.7152 * static_cast<double>(sum_g) +
                              0.0722 * static_cast<double>(sum_b);
            }
            else {
              for (int x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(x) * 4;
                u8_row[i + 0] = float_to_u8(row_work[i + 0]);
                u8_row[i + 1] = float_to_u8(row_work[i + 1]);
                u8_row[i + 2] = float_to_u8(row_work[i + 2]);
                u8_row[i + 3] = 255;
              }
            }

            if (has_depth) {
              const float *dep_in = nullptr;
              if (src_depth_f32 != nullptr) {
                dep_in = src_depth_f32 + row_px;
              }
              else {
                math::half_to_float_array(
                    src_depth_f16 + row_px, row_dep.data(), static_cast<size_t>(w));
                dep_in = row_dep.data();
              }
              float *dep_out = depth_ptr + row_px;
              const float clip_span = far_clip - near_clip;
              for (int x = 0; x < w; ++x) {
                float z = dep_in[x];
                if (!std::isfinite(z)) {
                  z = far_clip;
                }
                const float denom = std::max(z, 1e-6f) * clip_span;
                dep_out[x] = std::clamp(far_clip * (z - near_clip) / denom, 0.0f, 1.0f);
              }
            }

            if (has_motion) {
              const float *mot_in = nullptr;
              if (src_motion_f32 != nullptr) {
                mot_in = src_motion_f32 + row_px * 4;
              }
              else {
                math::half_to_float_array(
                    src_motion_f16 + row_px * 4, row_mot.data(), static_cast<size_t>(w) * 4);
                mot_in = row_mot.data();
              }
              float *mot_out = motion_ptr + row_px * 2;
              bool row_nonzero = false;
              for (int x = 0; x < w; ++x) {
                const float vx = mot_in[static_cast<size_t>(x) * 4 + 0];
                const float vy = mot_in[static_cast<size_t>(x) * 4 + 1];
                const float mx = std::isfinite(vx) ? (vx * motion_sign) : 0.0f;
                const float my = std::isfinite(vy) ? (-vy * motion_sign) : 0.0f;
                mot_out[static_cast<size_t>(x) * 2 + 0] = mx;
                mot_out[static_cast<size_t>(x) * 2 + 1] = my;
                if (std::fabs(mx) > 1e-6f || std::fabs(my) > 1e-6f) {
                  row_nonzero = true;
                }
              }
              if (row_nonzero) {
                acc.motion_nonzero = true;
              }
            }
          }
          return acc;
        },
        [](const PrepReduce &a, const PrepReduce &b) -> PrepReduce {
          return {a.luma_acc + b.luma_acc, a.motion_nonzero || b.motion_nonzero};
        });

    const float mean_luma = need_luma ?
                                static_cast<float>(prep.luma_acc /
                                                   (255.0 * static_cast<double>(pixel_count))) :
                                -1.0f;

    const bool mblur_enabled = (this->context().get_render_data().mode & R_MBLUR) != 0;
    const bool motion_zeroed_by_mblur = has_motion && mblur_enabled && !prep.motion_nonzero;
    if (motion_zeroed_by_mblur) {
      const bool zh = is_zh_ui();
      this->add_warning(
          nodes::NodeWarningType::Warning,
          zh ? "渲染设置开启了“运动模糊”，Blender 已清空 Vector（运动）通道，DLSS 5 动画时序可能出现闪烁；建议关闭运动模糊，或在合成器中使用矢量模糊替代" :
               "Render Motion Blur is enabled, which zeroes Blender's Vector pass and may cause "
               "DLSS 5 temporal flicker. Disable Motion Blur or use compositor Vector Blur instead");
    }
    const float *effective_motion_ptr = motion_zeroed_by_mblur ? nullptr : motion_ptr;

    const int frame = this->context().get_frame_number();
    const std::string dll_path_str(abs_dll_path);

    /* Assign an isolated D3D12 + NGX temporal stream per (viewport/render, scene, node,
     * compute context / node-group instance, stereo view). Automatically prune closed scenes
     * and evict least-recently-used streams above the per-category cap. */
    const uint32_t scene_uid = (scene.id.orig_id != nullptr) ? scene.id.orig_id->session_uid :
                                                               scene.id.session_uid;
    const ComputeContextHash ctx_hash = this->get_compute_context().hash();
    StreamKey stream_key;
    stream_key.is_viewport = is_viewport ? 1 : 0;
    stream_key.scene_uid = scene_uid;
    stream_key.node_id = this->node().identifier;
    stream_key.ctx_v1 = ctx_hash.v1;
    stream_key.ctx_v2 = ctx_hash.v2;
    const StringRef view_name = this->context().get_view_name();
    stream_key.view_name.assign(view_name.data(), static_cast<size_t>(view_name.size()));

    std::set<uint32_t> live_scene_uids;
    live_scene_uids.insert(scene_uid);
    const Main &bmain = this->context().get_main();
    for (const Scene &s : bmain.scenes) {
      const uint32_t uid = (s.id.orig_id != nullptr) ? s.id.orig_id->session_uid :
                                                       s.id.session_uid;
      live_scene_uids.insert(uid);
    }

    int32_t stream_id = 0;
    int32_t active_streams = 1;
    bool reset_history = true;
    std::vector<int32_t> stale_streams;
    {
      StreamManager &mgr = stream_manager();
      std::lock_guard<std::mutex> lock(mgr.mutex);

      for (auto it = mgr.entries.begin(); it != mgr.entries.end();) {
        if (live_scene_uids.find(it->first.scene_uid) == live_scene_uids.end()) {
          stale_streams.push_back(it->second.stream_id);
          it = mgr.entries.erase(it);
        }
        else {
          ++it;
        }
      }

      StreamEntry &entry = mgr.entries[stream_key];
      if (entry.stream_id == 0) {
        entry.stream_id = mgr.next_stream_id++;
        if (mgr.next_stream_id <= 0) {
          mgr.next_stream_id = 1;
        }
      }
      entry.last_used_seq = ++mgr.use_seq;
      stream_id = entry.stream_id;

      const int max_in_cat = is_viewport ? kMaxViewportStreams : kMaxRenderStreams;
      int cat_count = 0;
      for (const auto &kv : mgr.entries) {
        if (kv.first.is_viewport == stream_key.is_viewport) {
          ++cat_count;
        }
      }
      while (cat_count > max_in_cat) {
        auto victim = mgr.entries.end();
        for (auto it = mgr.entries.begin(); it != mgr.entries.end(); ++it) {
          if (it->first.is_viewport != stream_key.is_viewport || it->first == stream_key) {
            continue;
          }
          if (victim == mgr.entries.end() || it->second.last_used_seq < victim->second.last_used_seq)
          {
            victim = it;
          }
        }
        if (victim == mgr.entries.end()) {
          break;
        }
        stale_streams.push_back(victim->second.stream_id);
        mgr.entries.erase(victim);
        --cat_count;
      }
      active_streams = std::max(cat_count, 1);

      const StreamHistory &h = entry.history;
      const bool same_stream_cfg = h.valid && h.width == size.x && h.height == size.y &&
                                   h.preset == dlss_settings.preset &&
                                   h.style == dlss_settings.style && h.dll_path == dll_path_str;
      const bool consecutive = same_stream_cfg && (frame == h.frame + 1);
      const bool scene_cut = (cut_threshold > 0.0f && h.mean_luma >= 0.0f && mean_luma >= 0.0f &&
                              std::fabs(mean_luma - h.mean_luma) > cut_threshold);
      reset_history = force_reset || !use_temporal || !consecutive || scene_cut;
    }

    for (const int32_t stale_id : stale_streams) {
      dlss5::release_stream(stale_id);
    }

    const auto t_prep_done = std::chrono::steady_clock::now();

    dlss5::ProcessResult dlss_res;
    bool eval_reset = reset_history;
    if (reset_history && warmup_frames > 0) {
      for (int w_idx = 0; w_idx < warmup_frames; ++w_idx) {
        dlss_res = dlss5::process_frame(dll_path_str,
                                        size.x,
                                        size.y,
                                        disp_in_u8,
                                        depth_ptr,
                                        nullptr,
                                        w_idx == 0,
                                        stream_id,
                                        dlss_settings,
                                        disp_out_u8);
        if (!dlss_res.ok) {
          break;
        }
      }
      if (!dlss_res.ok) {
        {
          StreamManager &mgr = stream_manager();
          std::lock_guard<std::mutex> lock(mgr.mutex);
          auto it = mgr.entries.find(stream_key);
          if (it != mgr.entries.end()) {
            it->second.history.valid = false;
          }
        }
        dlss5::StreamStats err_stats;
        err_stats.ok = false;
        err_stats.width = size.x;
        err_stats.height = size.y;
        err_stats.preset = dlss_settings.preset;
        err_stats.style = dlss_settings.style;
        err_stats.passes = dlss_settings.passes;
        err_stats.stream_id = stream_id;
        err_stats.active_streams = active_streams;
        err_stats.has_depth = (depth_ptr != nullptr);
        err_stats.has_motion = (effective_motion_ptr != nullptr);
        err_stats.motion_zeroed_by_mblur = motion_zeroed_by_mblur;
        err_stats.gpu_compositor = use_gpu;
        err_stats.error = dlss_res.error;
        dlss5::record_stats(hud_slot, err_stats);

        this->add_warning(nodes::NodeWarningType::Error, dlss_res.error);
        output_image.share_data(input_image);
        return;
      }
      eval_reset = false;
    }

    dlss_res = dlss5::process_frame(dll_path_str,
                                    size.x,
                                    size.y,
                                    disp_in_u8,
                                    depth_ptr,
                                    effective_motion_ptr,
                                    eval_reset,
                                    stream_id,
                                    dlss_settings,
                                    disp_out_u8);
    const auto t_dlss_done = std::chrono::steady_clock::now();

    if (!dlss_res.ok) {
      {
        StreamManager &mgr = stream_manager();
        std::lock_guard<std::mutex> lock(mgr.mutex);
        auto it = mgr.entries.find(stream_key);
        if (it != mgr.entries.end()) {
          it->second.history.valid = false;
        }
      }
      dlss5::StreamStats err_stats;
      err_stats.ok = false;
      err_stats.width = size.x;
      err_stats.height = size.y;
      err_stats.preset = dlss_settings.preset;
      err_stats.style = dlss_settings.style;
      err_stats.passes = dlss_settings.passes;
      err_stats.stream_id = stream_id;
      err_stats.active_streams = active_streams;
      err_stats.has_depth = (depth_ptr != nullptr);
      err_stats.has_motion = (effective_motion_ptr != nullptr);
      err_stats.motion_zeroed_by_mblur = motion_zeroed_by_mblur;
      err_stats.gpu_compositor = use_gpu;
      err_stats.error = dlss_res.error;
      dlss5::record_stats(hud_slot, err_stats);

      this->add_warning(nodes::NodeWarningType::Error, dlss_res.error);
      output_image.share_data(input_image);
      return;
    }

    {
      StreamManager &mgr = stream_manager();
      std::lock_guard<std::mutex> lock(mgr.mutex);
      auto it = mgr.entries.find(stream_key);
      if (it != mgr.entries.end()) {
        StreamHistory &h = it->second.history;
        h.valid = true;
        h.frame = frame;
        h.width = size.x;
        h.height = size.y;
        h.preset = dlss_settings.preset;
        h.style = dlss_settings.style;
        h.mean_luma = mean_luma;
        h.dll_path = dll_path_str;
      }
    }

    /* Map DLSS 5 output back to scene-linear space across L1/L2-resident scanline strips,
     * skipping inverse OCIO evaluation on masked-out or unchanged pixels. */
    float *dst_f32 = nullptr;
    uint16_t *dst_f16 = nullptr;
    Result fallback_cpu_output = this->context().create_result(output_image.type(),
                                                               output_image.precision());
    bool use_fallback_upload = false;
    if (use_gpu) {
      output_image.allocate_texture(domain);
      const gpu::TextureFormat out_fmt = GPU_texture_format(output_image.gpu_texture());
      if (out_fmt == gpu::TextureFormat::SFLOAT_16_16_16_16) {
        dst_f16 = scratch.out_f16.ensure(pixel_count * 4);
      }
      else if (out_fmt == gpu::TextureFormat::SFLOAT_32_32_32_32) {
        dst_f32 = scratch.out_f32.ensure(pixel_count * 4);
      }
      else {
        use_fallback_upload = true;
        output_image.free();
        fallback_cpu_output.allocate_texture(domain, false, ResultStorageType::CPUImage);
        dst_f32 = static_cast<float *>(fallback_cpu_output.cpu_data_for_write().data());
      }
    }
    else {
      output_image.allocate_texture(domain);
      dst_f32 = static_cast<float *>(output_image.cpu_data_for_write().data());
    }

    auto finalize_pixel = [&](const float3 &orig_in,
                              const float orig_a,
                              float3 dlss_rgb,
                              const float m,
                              float *dst_px) {
      const float3 orig(
          sanitize_finite(orig_in.x), sanitize_finite(orig_in.y), sanitize_finite(orig_in.z));
      dlss_rgb.x = sanitize_finite_nonneg(dlss_rgb.x);
      dlss_rgb.y = sanitize_finite_nonneg(dlss_rgb.y);
      dlss_rgb.z = sanitize_finite_nonneg(dlss_rgb.z);

      if (color_strength < 0.9999f) {
        const float orig_arr[3] = {orig.x, orig.y, orig.z};
        const float dlss_arr[3] = {dlss_rgb.x, dlss_rgb.y, dlss_rgb.z};
        const float l_orig = IMB_colormanagement_get_luminance(orig_arr);
        const float l_new = IMB_colormanagement_get_luminance(dlss_arr);
        float3 luma_only;
        if (std::isfinite(l_orig) && l_orig > 1e-4f) {
          const float ratio = std::clamp(l_new / l_orig, 0.0f, 4.0f);
          luma_only = orig * ratio;
        }
        else {
          const float dl = std::isfinite(l_new) ?
                               std::max(l_new - std::max(l_orig, 0.0f), 0.0f) :
                               0.0f;
          luma_only = orig + float3(dl);
        }
        dlss_rgb = math::interpolate(luma_only, dlss_rgb, color_strength);
      }

      if (max_brighten_ratio > 0.0f) {
        const float orig_arr[3] = {orig.x, orig.y, orig.z};
        const float cur_arr[3] = {dlss_rgb.x, dlss_rgb.y, dlss_rgb.z};
        const float l_orig = IMB_colormanagement_get_luminance(orig_arr);
        const float l_cur = IMB_colormanagement_get_luminance(cur_arr);
        const float max_l = std::max(std::isfinite(l_orig) ? l_orig : 0.0f, 0.01f) *
                            max_brighten_ratio;
        if (std::isfinite(l_cur) && l_cur > max_l && l_cur > 1e-6f) {
          dlss_rgb *= (max_l / l_cur);
        }
      }

      const float3 final_rgb = (m < 0.9999f) ? math::interpolate(orig, dlss_rgb, m) : dlss_rgb;
      dst_px[0] = sanitize_finite_nonneg(final_rgb.x);
      dst_px[1] = sanitize_finite_nonneg(final_rgb.y);
      dst_px[2] = sanitize_finite_nonneg(final_rgb.z);
      dst_px[3] = sanitize_alpha(orig_a);
    };

    threading::parallel_for(IndexRange(size.y), strip_grain, [&](const IndexRange y_range) {
      std::vector<float> row_inv_out(static_cast<size_t>(w) * 4);
      std::vector<float> row_inv_in;
      if (preserve_hdr) {
        row_inv_in.resize(static_cast<size_t>(w) * 4);
      }
      std::vector<int> active_x(static_cast<size_t>(w));
      std::vector<float> row_src;
      if (src_color_f16 != nullptr) {
        row_src.resize(static_cast<size_t>(w) * 4);
      }
      std::vector<float> row_mask;
      if (has_mask_image && src_mask_f16 != nullptr) {
        row_mask.resize(static_cast<size_t>(w));
      }
      std::vector<float> row_dst;
      if (dst_f16 != nullptr) {
        row_dst.resize(static_cast<size_t>(w) * 4);
      }

      for (const int64_t y : y_range) {
        const size_t row_px = static_cast<size_t>(y) * static_cast<size_t>(w);

        const float *lin_row = nullptr;
        if (src_color_f32 != nullptr) {
          lin_row = src_color_f32 + row_px * 4;
        }
        else {
          math::half_to_float_array(
              src_color_f16 + row_px * 4, row_src.data(), static_cast<size_t>(w) * 4);
          lin_row = row_src.data();
        }

        const float *mask_row = nullptr;
        if (has_mask_image) {
          if (src_mask_f32 != nullptr) {
            mask_row = src_mask_f32 + row_px;
          }
          else {
            math::half_to_float_array(
                src_mask_f16 + row_px, row_mask.data(), static_cast<size_t>(w));
            mask_row = row_mask.data();
          }
        }

        float *out_row = (dst_f32 != nullptr) ? (dst_f32 + row_px * 4) : row_dst.data();
        const uint8_t *u8_out = disp_out_u8 + row_px * 4;
        const uint8_t *u8_in = disp_in_u8 + row_px * 4;

        int active_len = 0;
        for (int x = 0; x < w; ++x) {
          const size_t px4 = static_cast<size_t>(x) * 4;
          const float *op = lin_row + px4;
          const float m = has_mask_image ? sanitize_mask(mask_row[x]) : scalar_mask;
          if (m <= 0.0f) {
            out_row[px4 + 0] = sanitize_finite(op[0]);
            out_row[px4 + 1] = sanitize_finite(op[1]);
            out_row[px4 + 2] = sanitize_finite(op[2]);
            out_row[px4 + 3] = sanitize_alpha(op[3]);
            continue;
          }

          const uint8_t *po = u8_out + px4;
          const uint8_t *pi = u8_in + px4;
          const bool orig_finite = std::isfinite(op[0]) && std::isfinite(op[1]) &&
                                   std::isfinite(op[2]);
          if (preserve_hdr && orig_finite && po[0] == pi[0] && po[1] == pi[1] && po[2] == pi[2]) {
            const float3 orig(op[0], op[1], op[2]);
            const float3 dlss_rgb(
                std::max(orig.x, 0.0f), std::max(orig.y, 0.0f), std::max(orig.z, 0.0f));
            finalize_pixel(orig, op[3], dlss_rgb, m, out_row + px4);
            continue;
          }

          const size_t k4 = static_cast<size_t>(active_len) * 4;
          active_x[active_len] = x;
          row_inv_out[k4 + 0] = static_cast<float>(po[0]) / 255.0f;
          row_inv_out[k4 + 1] = static_cast<float>(po[1]) / 255.0f;
          row_inv_out[k4 + 2] = static_cast<float>(po[2]) / 255.0f;
          row_inv_out[k4 + 3] = 1.0f;
          if (preserve_hdr) {
            row_inv_in[k4 + 0] = static_cast<float>(pi[0]) / 255.0f;
            row_inv_in[k4 + 1] = static_cast<float>(pi[1]) / 255.0f;
            row_inv_in[k4 + 2] = static_cast<float>(pi[2]) / 255.0f;
            row_inv_in[k4 + 3] = 1.0f;
          }
          ++active_len;
        }

        if (active_len > 0) {
          if (!inv_noop) {
            inv_processor.apply(row_inv_out.data(), active_len, 1, 4, false);
            if (preserve_hdr) {
              inv_processor.apply(row_inv_in.data(), active_len, 1, 4, false);
            }
          }

          for (int k = 0; k < active_len; ++k) {
            const int x = active_x[k];
            const size_t px4 = static_cast<size_t>(x) * 4;
            const size_t k4 = static_cast<size_t>(k) * 4;
            const float *op = lin_row + px4;
            const float m = has_mask_image ? sanitize_mask(mask_row[x]) : scalar_mask;

            const float inv_out_r = sanitize_finite_nonneg(row_inv_out[k4 + 0]);
            const float inv_out_g = sanitize_finite_nonneg(row_inv_out[k4 + 1]);
            const float inv_out_b = sanitize_finite_nonneg(row_inv_out[k4 + 2]);

            const float3 orig(std::isfinite(op[0]) ? op[0] : inv_out_r,
                              std::isfinite(op[1]) ? op[1] : inv_out_g,
                              std::isfinite(op[2]) ? op[2] : inv_out_b);

            float3 dlss_rgb;
            if (preserve_hdr) {
              const float inv_in_r = sanitize_finite_nonneg(row_inv_in[k4 + 0]);
              const float inv_in_g = sanitize_finite_nonneg(row_inv_in[k4 + 1]);
              const float inv_in_b = sanitize_finite_nonneg(row_inv_in[k4 + 2]);
              dlss_rgb.x = std::isfinite(op[0]) ?
                               sanitize_finite_nonneg(op[0] + (inv_out_r - inv_in_r)) :
                               inv_out_r;
              dlss_rgb.y = std::isfinite(op[1]) ?
                               sanitize_finite_nonneg(op[1] + (inv_out_g - inv_in_g)) :
                               inv_out_g;
              dlss_rgb.z = std::isfinite(op[2]) ?
                               sanitize_finite_nonneg(op[2] + (inv_out_b - inv_in_b)) :
                               inv_out_b;
            }
            else {
              dlss_rgb.x = inv_out_r;
              dlss_rgb.y = inv_out_g;
              dlss_rgb.z = inv_out_b;
            }

            finalize_pixel(orig, op[3], dlss_rgb, m, out_row + px4);
          }
        }

        if (dst_f16 != nullptr) {
          math::float_to_half_make_finite_array(
              out_row, dst_f16 + row_px * 4, static_cast<size_t>(w) * 4);
        }
      }
    });

    if (use_gpu) {
      if (dst_f16 != nullptr) {
        GPU_texture_update(output_image.gpu_texture(), GPU_DATA_HALF_FLOAT, dst_f16);
      }
      else if (!use_fallback_upload) {
        GPU_texture_update(output_image.gpu_texture(), GPU_DATA_FLOAT, dst_f32);
      }
      else {
        Result gpu_output = fallback_cpu_output.upload_to_gpu(true);
        output_image.share_data(gpu_output);
        gpu_output.release();
        fallback_cpu_output.release();
      }
    }
    else {
      fallback_cpu_output.release();
    }

    scratch_lock.unlock();

    const auto t_end = std::chrono::steady_clock::now();
    dlss5::StreamStats ok_stats;
    ok_stats.ok = true;
    ok_stats.width = size.x;
    ok_stats.height = size.y;
    ok_stats.preset = dlss_settings.preset;
    ok_stats.style = dlss_settings.style;
    ok_stats.passes = dlss_settings.passes;
    ok_stats.stream_id = stream_id;
    ok_stats.active_streams = active_streams;
    ok_stats.has_depth = (depth_ptr != nullptr);
    ok_stats.has_motion = (effective_motion_ptr != nullptr);
    ok_stats.motion_zeroed_by_mblur = motion_zeroed_by_mblur;
    ok_stats.gpu_compositor = use_gpu;
    ok_stats.prep_ms = ms_between(t_start, t_prep_done);
    ok_stats.dlss_ms = ms_between(t_prep_done, t_dlss_done);
    ok_stats.post_ms = ms_between(t_dlss_done, t_end);
    ok_stats.total_ms = ms_between(t_start, t_end);
    ok_stats.adapter_name = dlss_res.adapter_name;
    dlss5::record_stats(hud_slot, ok_stats);

    if (profile_logging_enabled()) {
      std::printf(
          "[DLSS5] stream=%d (active=%d, vp=%d) %dx%d gpu=%d reset=%d mblur_zero=%d prep=%.2f dlss=%.2f out=%.2f total=%.2f ms\n",
          stream_id,
          active_streams,
          is_viewport ? 1 : 0,
          size.x,
          size.y,
          use_gpu ? 1 : 0,
          eval_reset ? 1 : 0,
          motion_zeroed_by_mblur ? 1 : 0,
          ok_stats.prep_ms,
          ok_stats.dlss_ms,
          ok_stats.post_ms,
          ok_stats.total_ms);
      std::fflush(stdout);
    }
  }

 private:
  const Camera *get_camera()
  {
    const Scene &scene = this->context().get_scene();
    Object *marker_camera = BKE_scene_camera_switch_find(&scene,
                                                         this->context().get_frame_number());
    const Object *camera_object = marker_camera ? marker_camera : scene.camera;
    if (!camera_object || camera_object->type != OB_CAMERA) {
      return nullptr;
    }
    return reinterpret_cast<const Camera *>(camera_object->data);
  }
};

static NodeOperation *get_compositor_operation(Context &context, const bNode &node)
{
  return new DLSS5Operation(context, node);
}

static void node_register()
{
  static bke::bNodeType ntype;

  cmp_node_type_base(&ntype, "CompositorNodeDLSS5"_ustr, CMP_NODE_DLSS5);
  ntype.ui_name = "DLSS 5";
  ntype.ui_description = "Enhance image using NVIDIA DLSS 5 Neural Rendering";
  ntype.enum_name_legacy = "DLSS5";
  ntype.nclass = NODE_CLASS_OP_FILTER;
  ntype.declare = node_declare;
  ntype.draw_buttons = node_draw_buttons;
  ntype.default_width = bke::NodeWidth::_240;
  ntype.initfunc = node_init;
  bke::node_type_storage(
      ntype, "NodeDLSS5", node_free_standard_storage, node_copy_standard_storage);
  ntype.get_compositor_operation = get_compositor_operation;

  bke::node_register_type(ntype);
}
NOD_REGISTER_NODE(node_register)

}  // namespace blender::nodes::node_composite_dlss5_cc
