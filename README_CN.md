# Blender DLSS 5 Fork（Blender 5.3.1 + 原生 DLSS 5 神经渲染版）

[English](README.md) | **简体中文**

基于官方 **Blender 5.3.1**（上游提交 `6dba84d904e6`，分支 `blender-v5.3-release`）构建的定制分支，内置原生 C++ **NVIDIA DLSS 5 Neural Rendering** 合成器节点（`CompositorNodeDLSS5`）与实时性能监控叠层（Overlay HUD），且不打包任何闭源 NVIDIA 运行时 DLL。

---

## 核心特性

- **原生 C++ 内存直通管线（零临时 EXR 落盘 + 多线程条带化加速）**
  直接运行在 Blender 合成器（CPU / GPU）与 **3D 视口实时合成器（Viewport Compositor）** 内存中，无需像传统 Python 插件那样劫持渲染输出读写临时多通道 EXR 文件。内置 L1/L2 缓存驻留的多线程扫描行条带化 OCIO 正/逆色彩转换、按流持久化 64 字节对齐缓冲池与原生半精度（FP16）/全精度（FP32）显存直传，大幅压缩 `prep` 与 `out` 非推理开销；`DLSS 5` 节点之后可正常串联 `眩光 (Glare)`、调色等任意下游合成节点。
- **不包含闭源 DLL，严格遵循 GPL-3.0 合规**
  本仓库与构建产物**不包含** `nvngx_dlssnr.dll`。节点自身界面保持纯净无路径框；在 **`编辑 → 偏好设置 → 系统 → NVIDIA DLSS 5`**（或 `文件路径 → 渲染`）中选择一次 `nvngx_dlssnr.dll` 即可跨会话、跨工程自动持久记忆。未指定或找不到 DLL 时，节点与视图右下角叠层均会明确提示 **`无 DLSS`**。
- **运行时模型热切换（NGX Feature 实时重建）**
  在同分辨率下切换 `Preset`（如 `Original (Honest Tench)` 与 `Optimized (FP8)`）或 `Style`（`Standard` / `Natural` / `Cinematic`）时，桥接层会自动同步 GPU 并释放重建 NGX Feature，立即生效无需重启。
- **Vulkan 多读者 Compute SSBO 内存屏障修复（根治 RTX 50 系 Blackwell 偶发黑皮/熄灯坏帧，`v5.3.1-r6`）**
  修复上游 Blender 5.3.1 Vulkan `VKCommandBuilder` 在同一命令缓冲区内对同一 Compute 写入的 SSBO 仅向首个读者插入 `SHADER_WRITE → SHADER_READ` 屏障、后续 Compute 读者跳过屏障的隐患（典型链路：EEVEE 灯光剔除 `Select → Sort → Zbin → Tiles` 与虚拟阴影贴图 VSM）。彻底根治 NVIDIA RTX 50 系（Blackwell）在长动画 EEVEE 正式渲染中偶发整屏局部光失效、角色皮肤与光照材质突现纯黑/半灰帧的问题，且完全不触及图形绘制 Pass、零性能回退。
- **逐节点独立 DLSS 5 Stream 流隔离与显存自动回收（`v5.3.1-r5`）**
  每个 DLSS 5 节点实例（同合成树多节点并发/串联、同一节点组多次实例化、多场景、立体多视图以及视口/正式渲染）均按 `(视口/渲染, Scene UID, 节点 ID, ComputeContextHash, 多视图名)` 分配独立 `stream_id`、D3D12 缓冲、NGX Feature 句柄（`{stream, pass}`）与时域历史状态，彻底杜绝多开串画面与每帧 Feature 重建震荡；已关闭场景的流显存自动回收，并带 LRU 上限保护（渲染流 16 / 视口流 8）及正式渲染期间的视口自动避让。
- **FP32/FP16 全路径 `NaN`/`Inf` 防穿透与运动模糊空矢量告警（`v5.3.1-r5`）**
  在 Full FP32 与 Half FP16 输出全路径（含 `Preserve HDR`、`Mask=0` 直通与 Alpha）彻底净化上游偶发的 `NaN`/`±Inf` 坏像素并完整保留有效 `> 1.0` HDR 高光，防止下游 `Glare (Bloom)` 爆发整帧全黑/全白；同步加固 Vulkan `VKTexturePool` 别名贴图屏障初始化（`stamp = 1`），并在渲染开启 `运动模糊` 导致 Blender 清空 `Vector` 通道时，于节点界面与右下角 HUD 即时发出提醒。
- **全套微调参数与遮罩支持**
  支持标量或图像级 `Mask` 混合遮罩、`Depth` 深度引导、`Motion` 运动矢量引导、`0 ~ 2` 扩展强度滑块、时域历史与切镜检测（`Temporal` 面板）以及高动态范围与色度保护（`Advanced` 面板）。
- **原生右下角实时性能详情叠层（Overlay HUD）**
  以下三个编辑器右上角的 **叠加层 (Overlays)** 菜单中均内置了原生 **`DLSS 5`** 开关，可在预览区右下角显示实时帧率（FPS）、分阶段耗时（`prep / dlss / out ms`）、分辨率、当前模型与风格、引导通道状态及显卡型号（纯 UI 叠层，绝不污染最终渲染成片）：
  - **3D 视口**：`视图叠加层 (Viewport Overlays)` → `文本 (Text)` → `DLSS 5`
  - **图像编辑器（F12 渲染结果 / 预览器）**：`叠加层 (Overlays)` → `图像 (Image)` → `DLSS 5`
  - **合成器节点编辑器（背景预览 Backdrop）**：`叠加层 (Overlays)` → `DLSS 5`
- **原生 C++ 双模 Material Design 3 界面引擎（默认原版 Classic + 内置 4 套深浅色主题）**
  在不改动任何 Blender 原生图标、且**默认保持官方 `Blender Dark`（`Classic`）外观与交互**的前提下，新增二进制兼容的 `ui_style = MD3` 渲染管线。在 **`编辑 → 偏好设置 → 主题`** 中选择 **`MD Dark` / `MD Light`**（暖琥珀）或 **`Hajimi MD Dark` / `Hajimi MD Light`**（紫罗兰），或手动切换 **`控件样式：Classic / Material Design 3`**，即可一键启用胶囊拨动开关、Expressive 软内角分段按钮组、带竖向滑块手柄的胶囊滑动条、一体化四圆角面板与节点内嵌子卡片、时间轴播放头亮度自适应文字，以及 60fps 零闲置开销的 GPU SDF 点击水波纹。
- **满血官方级硬件加速**
  完整启用 Cycles `CUDA`、`OptiX 8.0`、`DLSS Ray Reconstruction`、`HIP / HIP-RT`、`Intel oneAPI`、`Embree GPU`、`OpenImageDenoise`、`TBB Malloc Proxy` 与 `Vulkan` 后端。

---

## 快速上手

1. 打开 **`编辑 → 偏好设置 → 系统 → NVIDIA DLSS 5`**（或 `文件路径 → 渲染`），在 **`DLSS 5 DLL`** 路径框中选择本地的 `nvngx_dlssnr.dll` 文件（或所在目录）。**只需设置一次，后续重启 Blender 或打开其他工程均自动持久记忆。**
2. 进入 **合成器 (Compositor)**，启用节点并按 `Shift + A` → `滤镜 (Filter)` → **`DLSS 5`** 添加节点（未配置 DLL 时，节点与右下角叠层会显示 `无 DLSS`）。
3. 将渲染层的 `图像 (Image)` 接入 `DLSS 5` 的 `Image` 输入口，输出口接往 `眩光 (Glare)` 或 `组输出 / 合成输出`：
   - **推荐（显著提升空间准确度与动画时域稳定性）**：在视图层属性中开启 **Z (深度)** 与 **矢量 (Vector)** 通道，并分别连入 `DLSS 5` 节点的 `Depth` 与 `Motion` 输入口。
4. **开启 3D 视口实时预览**：在 3D 视口右上角着色下拉面板中，将 **合成器 (Compositor)** 设为 **`始终 (Always)`** 或 **`摄像机 (Camera)`**；如需监控实时帧率与推理耗时，请在 **视图叠加层 → 文本** 中勾选 **`DLSS 5`**。
5. **EEVEE 长动画渲染建议（`Ctrl + F12`）**：
   - **连接 `Vector` 通道时请关闭渲染设置中的 `运动模糊 (Motion Blur)`**：Blender 开启运动模糊后会静默清空 `Vector` 通道，导致 DLSS 5 时域推理出现灯光/边缘闪烁（触发时节点与右下角 HUD 均会提醒）。如需动感模糊，建议改在 `DLSS 5` 节点之后串联合成器 **`矢量模糊 (Vector Blur)`** 节点。
   - 程序已内置逐节点独立流隔离、FP32 `NaN`/`Inf` 防穿透与正式渲染期视口自动避让保护；为了避免 Blender EEVEE 自身在前台视口重绘时出现偶发干扰，建议渲染长动画前同时勾选顶部菜单的 **`渲染 → 锁定界面 (Lock Interface)`**。

---

## 节点参数一览

| 面板 | 参数 / 接口 | 说明 |
| :--- | :--- | :--- |
| **主控**<br>Main | `Image` / `Depth` / `Motion` / `Mask` | 主图像输入、可选深度（Z）与运动矢量（Vector）引导，以及 `0..1` 局部/全局混合遮罩 |
| | `Preset` | `Automatic`（310.9+ 默认映射 FP8）、`Original (Honest Tench)`（初代完整模型）、`Optimized (FP8)`（310.9 轻量化 FP8 加速模型）、`Preset 3`（预留槽位） |
| | `Style` | `Standard` / `Natural` / `Cinematic` 风格预设 |
| | `Intensity` / `Local Structure` / `Local Tone` | 全局神经渲染强度、局部结构锐度、局部影调对比（软上限 `0.0 ~ 2.0`） |
| | `Model Passes` | 单帧连续迭代次数（`1 ~ 16`，默认 `1`） |
| **皮肤细节**<br>Custom Skin Detail | `Custom Skin Detail` / `Skin Detail` | 启用后覆盖模型默认皮肤细节强度（软上限 `0.0 ~ 2.0`） |
| **时域稳定**<br>Temporal | `Temporal History` / `Reset History` | 跨连续动画帧保留时域历史，或强制重置历史帧 |
| | `Warmup Frames` | 历史重置时自动预热迭代的帧数（`0 ~ 16`） |
| | `Scene Cut Threshold` | 基于帧平均亮度跳变的自动切镜重置阈值（`0` 为关闭） |
| | `Invert Motion` / `Motion Scale` | 反转运动矢量方向 / 缩放运动矢量幅度 |
| **高级设置**<br>Advanced | `Auto Mask` / `Mask Blend Mode` | 模型内置自动遮罩开关与 `DLSSNR.MaskBlendMode`（310.9+）显式模式 |
| | `Preserve HDR` / `Max Brighten Ratio` | 保留超过 `1.0` 的线性高光比例及最大提亮倍率上限 |
| | `Color Strength` | 神经渲染色偏保留度（`1.0` 为完整色彩，`0.0` 为仅应用亮度变化并保留原图色度） |
| | `Pre-Exposure` / `Hide Indicator` | `DLSS.Pre.Exposure` 预曝光系数 / 自动裁剪屏蔽底层 NGX 调试水印 |

---

## 架构与核心源码变更

- [`intern/dlss5_bridge/`](intern/dlss5_bridge/)
  - `include/dlss5_bridge.h` & `intern/dlss5_bridge.cpp`：独立编译为 `blendlss5_nvngx.dll`，封装 D3D12 按流独立纹理缓冲管理、基于 Windows 并发运行时线程池的并行上传/回读分块拷贝与 NGX `Feature 18` 调用，支持 `{stream, pass}` 任意多流隔离及 `Preset` / `Style` 热重建。
  - `include/dlss5_runtime.hh` & `intern/dlss5_runtime.cc`：静态库 `bf_intern_dlss5_runtime`，负责线程安全动态加载桥接 DLL、规范化并持久化保存用户 `nvngx_dlssnr.dll` 路径，以及无锁争用的实时性能统计快照（含活跃流数量与运动模糊空矢量状态）。
- [`source/blender/nodes/composite/nodes/node_composite_dlss5.cc`](source/blender/nodes/composite/nodes/node_composite_dlss5.cc)
  原生 `CompositorNodeDLSS5` 节点声明、逐节点独立 `StreamManager`（按视口/渲染、Scene UID、节点 ID、`ComputeContextHash` 与视图名隔离，含关闭场景自动清理与 LRU 显存回收）、零开销 `Motion Blur` 空矢量检测、FP32/FP16 全路径 `NaN`/`Inf` 防穿透净化、正式渲染期间视口流自动避让、多线程条带化 OCIO 线性/显示空间往返转换、按类持久化缓冲池复用、原生 FP16/FP32 GPU 纹理直读直写、深度/运动矢量融合转换及 HDR 高光/色度保护。
- [`source/blender/gpu/vulkan/render_graph/vk_command_builder.cc`](source/blender/gpu/vulkan/render_graph/vk_command_builder.cc) & [`vk_resource_state_tracker.cc`](source/blender/gpu/vulkan/render_graph/vk_resource_state_tracker.cc)
  在 Vulkan RenderGraph 屏障提取周期内追踪本图被 Compute Shader 写入的 SSBO，确保后续 Compute 读者不再省略 `COMPUTE / SHADER_WRITE → COMPUTE / SHADER_READ` 屏障（根治 RTX 50 系 Blackwell 下 EEVEE `tile_main` 读到旧 `visible_count == 0` 导致局部光全灭黑皮的问题）；并在 `add_aliased_image` 中将别名贴图初始 `stamp` 设为 `1`，防止 `VKScheduler` 将初始传输前移越过前一个别名资源的同步屏障。
- **DNA / RNA / 偏好设置 / 菜单与视图叠层（Overlay HUD）**
  - [`source/blender/blenkernel/BKE_node_legacy_types.hh`](source/blender/blenkernel/BKE_node_legacy_types.hh)、[`source/blender/makesdna/DNA_node_types.h`](source/blender/makesdna/DNA_node_types.h)、[`source/blender/makesrna/intern/rna_nodetree.cc`](source/blender/makesrna/intern/rna_nodetree.cc)、[`source/blender/makesrna/intern/rna_userdef.cc`](source/blender/makesrna/intern/rna_userdef.cc)
  - [`source/blender/makesdna/DNA_view3d_types.h`](source/blender/makesdna/DNA_view3d_types.h)、[`source/blender/makesdna/DNA_space_enums.h`](source/blender/makesdna/DNA_space_enums.h)、[`source/blender/makesrna/intern/rna_space.cc`](source/blender/makesrna/intern/rna_space.cc)
  - [`source/blender/editors/util/ed_draw.cc`](source/blender/editors/util/ed_draw.cc)、[`source/blender/editors/space_view3d/view3d_draw.cc`](source/blender/editors/space_view3d/view3d_draw.cc)、[`source/blender/editors/space_image/space_image.cc`](source/blender/editors/space_image/space_image.cc)、[`source/blender/editors/space_node/node_draw.cc`](source/blender/editors/space_node/node_draw.cc)
  - [`scripts/startup/bl_ui/node_add_menu_compositor.py`](scripts/startup/bl_ui/node_add_menu_compositor.py)、[`scripts/startup/bl_ui/space_userpref.py`](scripts/startup/bl_ui/space_userpref.py)、[`scripts/startup/bl_ui/space_view3d.py`](scripts/startup/bl_ui/space_view3d.py)、[`scripts/startup/bl_ui/space_image.py`](scripts/startup/bl_ui/space_image.py)、[`scripts/startup/bl_ui/space_node.py`](scripts/startup/bl_ui/space_node.py)
- **原生双模 Material Design 3 界面引擎与内置主题（`v5.3.1-r4`）**
  - [`source/blender/makesdna/DNA_theme_types.h`](source/blender/makesdna/DNA_theme_types.h)、[`source/blender/makesrna/intern/rna_userdef.cc`](source/blender/makesrna/intern/rna_userdef.cc)、[`scripts/startup/bl_ui/space_userpref.py`](scripts/startup/bl_ui/space_userpref.py)（复用 `_pad3` 填充字节新增 `ThemeUI.ui_style`，默认 `UI_STYLE_CLASSIC`，100% 兼容 `.blend` 文件）
  - [`source/blender/gpu/shaders/gpu_shader_widget_base.bsl.hh`](source/blender/gpu/shaders/gpu_shader_widget_base.bsl.hh)、[`source/blender/editors/interface/interface_intern.hh`](source/blender/editors/interface/interface_intern.hh)、[`source/blender/editors/interface/interface_draw.cc`](source/blender/editors/interface/interface_draw.cc)、[`source/blender/editors/interface/interface_widgets.cc`](source/blender/editors/interface/interface_widgets.cc)、[`source/blender/editors/interface/interface_panel.cc`](source/blender/editors/interface/interface_panel.cc)、[`source/blender/editors/animation/time_scrub_ui.cc`](source/blender/editors/animation/time_scrub_ui.cc)、[`source/blender/editors/space_node/node_draw.cc`](source/blender/editors/space_node/node_draw.cc)
  - [`source/blender/editors/include/ED_screen.hh`](source/blender/editors/include/ED_screen.hh)、[`source/blender/editors/screen/area.cc`](source/blender/editors/screen/area.cc)、[`source/blender/editors/screen/screen_edit.cc`](source/blender/editors/screen/screen_edit.cc)、[`source/blender/editors/interface/interface_handlers.cc`](source/blender/editors/interface/interface_handlers.cc)、[`source/blender/windowmanager/intern/wm_draw.cc`](source/blender/windowmanager/intern/wm_draw.cc)（64 位按钮唯一身份哈希绑定的 SDF 点击水波纹与弹窗销毁即时清理）
  - [`scripts/presets/interface_theme/`](scripts/presets/interface_theme/)：`MD_Dark.xml`、`MD_Light.xml`、`Hajimi_MD_Dark.xml`、`Hajimi_MD_Light.xml`

---

## 从源码编译（Windows x64）

### 环境要求
1. **Visual Studio 2022**（勾选“使用 C++ 的桌面开发”，自带 CMake 与 Ninja）
2. **Git**（含 Git LFS，用于拉取 Blender 官方 Windows 预编译依赖库）
3. **可选 GPU SDK**：
   - NVIDIA [OptiX 8.0+ 头文件 (`NVIDIA/optix-dev`)](https://github.com/NVIDIA/optix-dev)（开启 Cycles OptiX 支持）
   - NVIDIA [DLSS SDK 头文件 (`NVIDIA/DLSS`)](https://github.com/NVIDIA/DLSS)（开启 Cycles DLSS Ray Reconstruction 支持）
   - NVIDIA CUDA Toolkit 12.8+（如需从源码重新编译 Cycles `.cubin` / `.ptx` 显卡内核）

### 编译步骤

```bat
:: 1. 克隆本仓库
git clone https://github.com/lsjllxhc/Blender-DLSS5-fork.git blender
cd blender

:: 2. 拉取 Blender 5.3 官方 Windows x64 预编译依赖库至 lib\windows_x64
git clone --depth 1 --branch blender-v5.3-release https://projects.blender.org/blender/lib-windows_x64.git lib/windows_x64

:: 3. 生成 Ninja 工程并编译安装
make.bat full ninja 2022 nobuild
cmake -B ..\build_windows_Full_x64_vc17_Release ^
  -DOPTIX_ROOT_DIR=path/to/optix-dev ^
  -DWITH_CYCLES_DEVICE_OPTIX=ON ^
  -DDLSS_SDK_ROOT=path/to/DLSS ^
  -DWITH_DLSS=ON ^
  -DWITH_CYCLES_DEVICE_HIPRT=ON ^
  -DWITH_CYCLES_DEVICE_ONEAPI=ON ^
  -DWITH_TBB_MALLOC_PROXY=ON
cmake --build ..\build_windows_Full_x64_vc17_Release --target install
```

编译完成后，可执行文件 `blender.exe` 与桥接库 `blendlss5_nvngx.dll` 位于 `..\build_windows_Full_x64_vc17_Release\bin\`。

---

## 开源许可与免责声明

- 本项目基于 [Blender](https://www.blender.org/) 修改，整体遵循 **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** 开源协议：
  - 完整 GPL-3.0 许可证文本：[`LICENSE`](LICENSE) 与 [`doc/license/GPL3-license.txt`](doc/license/GPL3-license.txt)
  - 上游 Blender 许可说明：[`COPYING`](COPYING) 与 [`doc/license/`](doc/license/)
  - 第三方依赖库许可汇总：[`release/license/license.md`](release/license/license.md)
- **免责声明**：本项目为非官方社区开源分支，与 Blender Foundation 及 NVIDIA Corporation 无隶属关系。NVIDIA、GeForce、OptiX 与 DLSS 均为 NVIDIA Corporation 的注册商标；本仓库不分发任何 NVIDIA 闭源二进制文件（如 `nvngx_dlssnr.dll`）。
