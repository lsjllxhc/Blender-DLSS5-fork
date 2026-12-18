/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "BLI_math_base.hh"
#include "BLI_math_vector.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_memory_utils.hh"
#include "BLI_path_utils.hh"
#include "BLI_string.hh"

#include "BLT_lang.hh"
#include "BLT_translation.hh"

#include "MEM_guardedalloc.h"

#include "DNA_camera_types.h"
#include "DNA_node_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"

#include "BKE_global.hh"
#include "BKE_main.hh"
#include "BKE_scene.hh"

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

static void node_draw_buttons(ui::Layout &layout, bContext * /*C*/, PointerRNA * /*ptr*/)
{
  if (!dlss5::is_platform_supported()) {
    layout.label(RPT_("Disabled. DLSS 5 requires Windows"), ICON_STATUS_ERROR);
    return;
  }
  const dlss5::DllStatus st = dlss5::check_dll_status();
  if (st != dlss5::DllStatus::Valid) {
    const bool zh = is_zh_ui();
    if (st == dlss5::DllStatus::Empty) {
      layout.label(zh ? "无 DLSS（未在偏好设置指定 DLL）" : "No DLSS (Set DLL in Preferences)",
                   ICON_STATUS_WARNING);
    }
    else {
      layout.label(zh ? "无 DLSS（找不到指定的 DLL）" : "No DLSS (DLL file not found)",
                   ICON_STATUS_WARNING);
    }
  }
}

using namespace blender::compositor;

namespace {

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

struct HistoryTracker {
  std::mutex mutex;
  StreamHistory streams[2]; /* 0 = final/compositor render, 1 = viewport */
};

HistoryTracker &history_tracker()
{
  static HistoryTracker tracker;
  return tracker;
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

inline uint8_t float_to_u8(const float v)
{
  const float clamped = std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f);
  return static_cast<uint8_t>(clamped);
}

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
        mask_is_scalar ? std::clamp(input_mask.get_single_value<float>(), 0.0f, 1.0f) : 1.0f;
    if (mask_is_scalar && scalar_mask <= 0.0f) {
      output_image.share_data(input_image);
      return;
    }

    const Domain domain = input_image.domain();
    const int2 size = domain.data_size;
    const int stream = this->context().is_viewport() ? 1 : 0;
    const bool use_gpu = this->context().use_gpu();

    /* Yield the GPU and bridge mutex completely to active F12 / Ctrl+F12 renders so the
     * 3D Viewport realtime compositor never contends with final animation rendering. */
    if (stream == 1 && G.is_rendering) {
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
      dlss5::record_stats(stream, err_stats);

      this->add_warning(nodes::NodeWarningType::Warning, node_warn);
      output_image.share_data(input_image);
      return;
    }

    char abs_dll_path[FILE_MAX];
    STRNCPY(abs_dll_path, configured_dll.c_str());

    Result cpu_image = this->context().create_result(input_image.type());
    Result cpu_depth = this->context().create_result(ResultType::Float);
    Result cpu_motion = this->context().create_result(ResultType::Float4);
    Result cpu_mask = this->context().create_result(ResultType::Float);
    BLI_SCOPED_DEFER([&]() {
      cpu_image.release();
      cpu_depth.release();
      cpu_motion.release();
      cpu_mask.release();
    });

    if (use_gpu) {
      Result downloaded = input_image.download_to_cpu();
      cpu_image.share_data(downloaded);
      downloaded.release();
    }
    else {
      cpu_image.share_data(input_image);
    }

    const bool has_mask_image = !mask_is_scalar && input_mask.domain().data_size == size;
    if (has_mask_image) {
      if (use_gpu) {
        Result downloaded = input_mask.download_to_cpu();
        cpu_mask.share_data(downloaded);
        downloaded.release();
      }
      else {
        cpu_mask.share_data(input_mask);
      }
    }

    const size_t pixel_count = static_cast<size_t>(size.x) * static_cast<size_t>(size.y);

    /* Optional Depth guide (convert Blender Z distance to D3D device depth 0..1). */
    std::vector<float> depth_buf;
    const Result &input_depth = this->get_input("Depth");
    if (!input_depth.is_single_value() && input_depth.domain().data_size == size) {
      if (use_gpu) {
        Result downloaded = input_depth.download_to_cpu();
        cpu_depth.share_data(downloaded);
        downloaded.release();
      }
      else {
        cpu_depth.share_data(input_depth);
      }

      float near_clip = 0.1f;
      float far_clip = 1000.0f;
      const Camera *camera = this->get_camera();
      if (camera != nullptr) {
        near_clip = std::max(camera->clip_start, 1e-4f);
        far_clip = std::max(camera->clip_end, near_clip + 1e-3f);
      }

      depth_buf.resize(pixel_count);
      parallel_for(size, [&](const int2 texel) {
        float z = cpu_depth.load_pixel<float>(texel);
        if (!std::isfinite(z)) {
          z = far_clip;
        }
        const float denom = std::max(z, 1e-6f) * (far_clip - near_clip);
        const float d = std::clamp(far_clip * (z - near_clip) / denom, 0.0f, 1.0f);
        depth_buf[static_cast<size_t>(texel.y) * size.x + texel.x] = d;
      });
    }

    /* Optional Motion guide (Blender Vector pass XY -> D3D +Y down pixel offset to prev frame). */
    std::vector<float> motion_buf;
    const Result &input_motion = this->get_input("Motion");
    if (!input_motion.is_single_value() && input_motion.domain().data_size == size) {
      if (use_gpu) {
        Result downloaded = input_motion.download_to_cpu();
        cpu_motion.share_data(downloaded);
        downloaded.release();
      }
      else {
        cpu_motion.share_data(input_motion);
      }

      const bool invert_motion = this->get_input("Invert Motion").get_single_value_default<bool>();
      const float sign = invert_motion ? -1.0f : 1.0f;

      motion_buf.resize(pixel_count * 2);
      parallel_for(size, [&](const int2 texel) {
        const float4 v = cpu_motion.load_pixel<float4>(texel);
        const size_t idx = (static_cast<size_t>(texel.y) * size.x + texel.x) * 2;
        motion_buf[idx + 0] = std::isfinite(v.x) ? (v.x * sign) : 0.0f;
        motion_buf[idx + 1] = std::isfinite(v.y) ? (-v.y * sign) : 0.0f;
      });
    }

    /* Convert scene-linear input to display-referred RGBA8 using the scene's OCIO view transform. */
    const Scene &scene = this->context().get_scene();
    ColormanageProcessor fwd_processor = ColormanageProcessor::display_processor_new(
        &scene.view_settings, &scene.display_settings, DISPLAY_SPACE_IMAGE_OUTPUT, false);
    ColormanageProcessor inv_processor = ColormanageProcessor::display_processor_new(
        &scene.view_settings, &scene.display_settings, DISPLAY_SPACE_IMAGE_OUTPUT, true);

    std::vector<float> linear_src(pixel_count * 4);
    std::vector<float> work_rgba(pixel_count * 4);
    parallel_for(size, [&](const int2 texel) {
      const Color c = cpu_image.load_pixel<Color>(texel);
      const size_t idx = (static_cast<size_t>(texel.y) * size.x + texel.x) * 4;
      linear_src[idx + 0] = c.r;
      linear_src[idx + 1] = c.g;
      linear_src[idx + 2] = c.b;
      linear_src[idx + 3] = c.a;

      work_rgba[idx + 0] = sanitize_linear(c.r);
      work_rgba[idx + 1] = sanitize_linear(c.g);
      work_rgba[idx + 2] = sanitize_linear(c.b);
      work_rgba[idx + 3] = 1.0f;
    });

    fwd_processor.apply(work_rgba.data(), size.x, size.y, 4, false);

    std::vector<uint8_t> disp_in_u8(pixel_count * 4);
    parallel_for(size, [&](const int2 texel) {
      const size_t idx = (static_cast<size_t>(texel.y) * size.x + texel.x) * 4;
      disp_in_u8[idx + 0] = float_to_u8(work_rgba[idx + 0]);
      disp_in_u8[idx + 1] = float_to_u8(work_rgba[idx + 1]);
      disp_in_u8[idx + 2] = float_to_u8(work_rgba[idx + 2]);
      disp_in_u8[idx + 3] = 255;
    });

    /* Read all DLSS 5 node parameters. */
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

    /* Optional mean display luminance for automatic scene-cut detection. */
    float mean_luma = -1.0f;
    if (cut_threshold > 0.0f) {
      double luma_sum = 0.0;
      for (size_t i = 0; i < pixel_count; ++i) {
        const size_t idx = i * 4;
        luma_sum += 0.2126 * disp_in_u8[idx + 0] + 0.7152 * disp_in_u8[idx + 1] +
                    0.0722 * disp_in_u8[idx + 2];
      }
      mean_luma = static_cast<float>(luma_sum / (255.0 * static_cast<double>(pixel_count)));
    }

    const int frame = this->context().get_frame_number();
    const std::string dll_path_str(abs_dll_path);

    bool reset_history = true;
    {
      HistoryTracker &tracker = history_tracker();
      std::lock_guard<std::mutex> lock(tracker.mutex);
      const StreamHistory &h = tracker.streams[stream];
      const bool same_stream_cfg = h.valid && h.width == size.x && h.height == size.y &&
                                   h.preset == dlss_settings.preset &&
                                   h.style == dlss_settings.style && h.dll_path == dll_path_str;
      const bool consecutive = same_stream_cfg && (frame == h.frame + 1);
      const bool scene_cut = (cut_threshold > 0.0f && h.mean_luma >= 0.0f && mean_luma >= 0.0f &&
                              std::fabs(mean_luma - h.mean_luma) > cut_threshold);
      reset_history = force_reset || !use_temporal || !consecutive || scene_cut;
    }

    std::vector<uint8_t> disp_out_u8(pixel_count * 4);
    const float *depth_ptr = depth_buf.empty() ? nullptr : depth_buf.data();
    const float *motion_ptr = motion_buf.empty() ? nullptr : motion_buf.data();

    const auto t_prep_done = std::chrono::steady_clock::now();

    dlss5::ProcessResult dlss_res;
    bool eval_reset = reset_history;
    if (reset_history && warmup_frames > 0) {
      for (int w_idx = 0; w_idx < warmup_frames; ++w_idx) {
        dlss_res = dlss5::process_frame(dll_path_str,
                                        size.x,
                                        size.y,
                                        disp_in_u8.data(),
                                        depth_ptr,
                                        nullptr,
                                        w_idx == 0,
                                        stream,
                                        dlss_settings,
                                        disp_out_u8.data());
        if (!dlss_res.ok) {
          break;
        }
      }
      if (!dlss_res.ok) {
        {
          HistoryTracker &tracker = history_tracker();
          std::lock_guard<std::mutex> lock(tracker.mutex);
          tracker.streams[stream].valid = false;
        }
        dlss5::StreamStats err_stats;
        err_stats.ok = false;
        err_stats.width = size.x;
        err_stats.height = size.y;
        err_stats.preset = dlss_settings.preset;
        err_stats.style = dlss_settings.style;
        err_stats.passes = dlss_settings.passes;
        err_stats.has_depth = (depth_ptr != nullptr);
        err_stats.has_motion = (motion_ptr != nullptr);
        err_stats.gpu_compositor = use_gpu;
        err_stats.error = dlss_res.error;
        dlss5::record_stats(stream, err_stats);

        this->add_warning(nodes::NodeWarningType::Error, dlss_res.error);
        output_image.share_data(input_image);
        return;
      }
      eval_reset = false;
    }

    dlss_res = dlss5::process_frame(dll_path_str,
                                    size.x,
                                    size.y,
                                    disp_in_u8.data(),
                                    depth_ptr,
                                    motion_ptr,
                                    eval_reset,
                                    stream,
                                    dlss_settings,
                                    disp_out_u8.data());
    const auto t_dlss_done = std::chrono::steady_clock::now();

    if (!dlss_res.ok) {
      {
        HistoryTracker &tracker = history_tracker();
        std::lock_guard<std::mutex> lock(tracker.mutex);
        tracker.streams[stream].valid = false;
      }
      dlss5::StreamStats err_stats;
      err_stats.ok = false;
      err_stats.width = size.x;
      err_stats.height = size.y;
      err_stats.preset = dlss_settings.preset;
      err_stats.style = dlss_settings.style;
      err_stats.passes = dlss_settings.passes;
      err_stats.has_depth = (depth_ptr != nullptr);
      err_stats.has_motion = (motion_ptr != nullptr);
      err_stats.gpu_compositor = use_gpu;
      err_stats.error = dlss_res.error;
      dlss5::record_stats(stream, err_stats);

      this->add_warning(nodes::NodeWarningType::Error, dlss_res.error);
      output_image.share_data(input_image);
      return;
    }

    {
      HistoryTracker &tracker = history_tracker();
      std::lock_guard<std::mutex> lock(tracker.mutex);
      StreamHistory &h = tracker.streams[stream];
      h.valid = true;
      h.frame = frame;
      h.width = size.x;
      h.height = size.y;
      h.preset = dlss_settings.preset;
      h.style = dlss_settings.style;
      h.mean_luma = mean_luma;
      h.dll_path = dll_path_str;
    }

    /* Map DLSS 5 output back to scene-linear space. */
    std::vector<float> inv_out(pixel_count * 4);
    parallel_for(size, [&](const int2 texel) {
      const size_t idx = (static_cast<size_t>(texel.y) * size.x + texel.x) * 4;
      inv_out[idx + 0] = static_cast<float>(disp_out_u8[idx + 0]) / 255.0f;
      inv_out[idx + 1] = static_cast<float>(disp_out_u8[idx + 1]) / 255.0f;
      inv_out[idx + 2] = static_cast<float>(disp_out_u8[idx + 2]) / 255.0f;
      inv_out[idx + 3] = 1.0f;
    });
    inv_processor.apply(inv_out.data(), size.x, size.y, 4, false);

    std::vector<float> inv_in;
    if (preserve_hdr) {
      inv_in.resize(pixel_count * 4);
      parallel_for(size, [&](const int2 texel) {
        const size_t idx = (static_cast<size_t>(texel.y) * size.x + texel.x) * 4;
        inv_in[idx + 0] = static_cast<float>(disp_in_u8[idx + 0]) / 255.0f;
        inv_in[idx + 1] = static_cast<float>(disp_in_u8[idx + 1]) / 255.0f;
        inv_in[idx + 2] = static_cast<float>(disp_in_u8[idx + 2]) / 255.0f;
        inv_in[idx + 3] = 1.0f;
      });
      inv_processor.apply(inv_in.data(), size.x, size.y, 4, false);
    }

    auto write_to_result = [&](Result &target) {
      parallel_for(size, [&](const int2 texel) {
        const size_t idx = (static_cast<size_t>(texel.y) * size.x + texel.x) * 4;
        const float3 orig(linear_src[idx + 0], linear_src[idx + 1], linear_src[idx + 2]);
        float3 dlss_rgb;
        if (preserve_hdr) {
          dlss_rgb.x = std::max(orig.x + (inv_out[idx + 0] - inv_in[idx + 0]), 0.0f);
          dlss_rgb.y = std::max(orig.y + (inv_out[idx + 1] - inv_in[idx + 1]), 0.0f);
          dlss_rgb.z = std::max(orig.z + (inv_out[idx + 2] - inv_in[idx + 2]), 0.0f);
        }
        else {
          dlss_rgb.x = std::max(inv_out[idx + 0], 0.0f);
          dlss_rgb.y = std::max(inv_out[idx + 1], 0.0f);
          dlss_rgb.z = std::max(inv_out[idx + 2], 0.0f);
        }

        if (color_strength < 0.9999f) {
          const float orig_arr[3] = {orig.x, orig.y, orig.z};
          const float dlss_arr[3] = {dlss_rgb.x, dlss_rgb.y, dlss_rgb.z};
          const float l_orig = IMB_colormanagement_get_luminance(orig_arr);
          const float l_new = IMB_colormanagement_get_luminance(dlss_arr);
          float3 luma_only;
          if (l_orig > 1e-4f) {
            const float ratio = std::min(l_new / l_orig, 4.0f);
            luma_only = orig * ratio;
          }
          else {
            const float dl = std::max(l_new - l_orig, 0.0f);
            luma_only = orig + float3(dl);
          }
          dlss_rgb = math::interpolate(luma_only, dlss_rgb, color_strength);
        }

        if (max_brighten_ratio > 0.0f) {
          const float orig_arr[3] = {orig.x, orig.y, orig.z};
          const float cur_arr[3] = {dlss_rgb.x, dlss_rgb.y, dlss_rgb.z};
          const float l_orig = IMB_colormanagement_get_luminance(orig_arr);
          const float l_cur = IMB_colormanagement_get_luminance(cur_arr);
          const float max_l = std::max(l_orig, 0.01f) * max_brighten_ratio;
          if (l_cur > max_l && l_cur > 1e-6f) {
            dlss_rgb *= (max_l / l_cur);
          }
        }

        const float m = has_mask_image ?
                            std::clamp(cpu_mask.load_pixel<float>(texel), 0.0f, 1.0f) :
                            scalar_mask;
        const float3 final_rgb = (m < 0.9999f) ? math::interpolate(orig, dlss_rgb, m) : dlss_rgb;
        const float a = linear_src[idx + 3];
        target.store_pixel(texel, Color(final_rgb.x, final_rgb.y, final_rgb.z, a));
      });
    };

    if (use_gpu) {
      Result cpu_output = this->context().create_result(output_image.type(),
                                                        output_image.precision());
      cpu_output.allocate_texture(domain, false, ResultStorageType::CPUImage);
      write_to_result(cpu_output);
      Result gpu_output = cpu_output.upload_to_gpu(true);
      output_image.share_data(gpu_output);
      gpu_output.release();
      cpu_output.release();
    }
    else {
      output_image.allocate_texture(domain);
      write_to_result(output_image);
    }

    const auto t_end = std::chrono::steady_clock::now();
    dlss5::StreamStats ok_stats;
    ok_stats.ok = true;
    ok_stats.width = size.x;
    ok_stats.height = size.y;
    ok_stats.preset = dlss_settings.preset;
    ok_stats.style = dlss_settings.style;
    ok_stats.passes = dlss_settings.passes;
    ok_stats.has_depth = (depth_ptr != nullptr);
    ok_stats.has_motion = (motion_ptr != nullptr);
    ok_stats.gpu_compositor = use_gpu;
    ok_stats.prep_ms = ms_between(t_start, t_prep_done);
    ok_stats.dlss_ms = ms_between(t_prep_done, t_dlss_done);
    ok_stats.post_ms = ms_between(t_dlss_done, t_end);
    ok_stats.total_ms = ms_between(t_start, t_end);
    ok_stats.adapter_name = dlss_res.adapter_name;
    dlss5::record_stats(stream, ok_stats);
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
