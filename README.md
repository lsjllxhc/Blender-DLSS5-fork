# Blender DLSS 5 Fork (Blender 5.3.1 + Native DLSS 5 Neural Rendering)

基于官方 **Blender 5.3.1**（上游提交 `6dba84d904e6`，分支 `blender-v5.3-release`）构建的定制分支，内置原生 C++ **NVIDIA DLSS 5 Neural Rendering** 合成器节点（`CompositorNodeDLSS5`）与实时性能叠层（Overlay HUD）。

A fork of **Blender 5.3.1** (`6dba84d904e6`) featuring a native C++ **NVIDIA DLSS 5 Neural Rendering** compositor node (`CompositorNodeDLSS5`) and native viewport/editor performance HUD overlays, without bundling any proprietary NVIDIA runtime DLLs.

---

## 核心特性 / Key Features

- **原生 C++ 内存直通管线（零临时 EXR 落盘）**
  直接运行在 Blender 合成器（CPU / GPU Compositor）与 **3D 视口实时合成器（Viewport Compositor）** 内部内存中，无需像传统 Python 插件那样劫持渲染输出读写临时多通道 EXR 文件。`DLSS 5` 节点之后可正常串联 `眩光 (Glare)`、`调色` 等任意下游合成节点。
- **不包含闭源 DLL，严格遵循 GPL-3.0 合规**
  本仓库与构建产物**不包含** `nvngx_dlssnr.dll`。节点自身界面保持纯净（无路径输入框），DLL 地址统一在 **`编辑 → 偏好设置 → 系统 → NVIDIA DLSS 5`**（或 `文件路径 → 渲染`）中选择一次即可自动跨会话持久记忆；未指定或找不到 DLL 时，节点与右下角详情叠层均会明确提示 **`无 DLSS`**。
- **运行时模型热切换（Live NGX Feature Rebuild）**
  在同分辨率下切换 `Preset`（如 `Original (Honest Tench)` 与 `Optimized (FP8)`）或 `Style`（`Standard` / `Natural` / `Cinematic`）时，桥接层会自动同步 GPU 并释放重建 NGX Feature，立即生效无需重启。
- **全套微调参数与遮罩支持**
  支持标量或图像级 `Mask` 混合遮罩、`Depth` 深度引导、`Motion` 运动矢量引导、`0 ~ 2` 扩展强度滑块、时域历史与切镜检测（`Temporal` 面板）以及高动态范围与色彩保留（`Advanced` 面板）。
- **原生右下角实时详情叠层（Overlay HUD）**
  在以下三个编辑器的右上角 **叠加层 (Overlays)** 菜单中均内置了原生 **`DLSS 5`** 开关，可在预览区右下角实时显示帧率（FPS）、分阶段耗时（`prep / dlss / out ms`）、分辨率、当前激活模型与风格、引导通道状态及显卡型号（纯 UI 叠层，绝不污染渲染输出图像）：
  - **3D 视口**：`视图叠加层 (Viewport Overlays)` → `文本 (Text)` → `DLSS 5`
  - **图像编辑器（F12 渲染结果 / 预览器）**：`叠加层 (Overlays)` → `图像 (Image)` → `DLSS 5`
  - **合成器节点编辑器（背景预览 Backdrop）**：`叠加层 (Overlays)` → `DLSS 5`
- **完整官方级硬件加速支持**
  编译配置启用完整 Cycles `CUDA`、`OptiX 8.0`、`DLSS Ray Reconstruction`、`HIP / HIP-RT`、`Intel oneAPI`、`Embree`、`OpenImageDenoise`、`TBB Malloc Proxy` 与 `Vulkan` 后端。

---

## 快速使用指南 / Quick Start

1. 打开 **`编辑 → 偏好设置 (Preferences)` → `系统 (System)` → `NVIDIA DLSS 5`**（或在 `文件路径 → 渲染` 中），在 **`DLSS 5 DLL`** 路径框中选择你本地的 `nvngx_dlssnr.dll` 文件（或所在文件夹）。**只需指定一次，之后重启 Blender 或打开任意工程均自动持久记忆**。
2. 打开 **合成器 (Compositor)**，勾选启用节点（或创建合成节点树），按 `Shift + A` → `滤镜 (Filter)` → **`DLSS 5`** 添加节点（若尚未配置 DLL，节点与右下角叠层会提示 `无 DLSS`）。
3. 将渲染层的 `图像 (Image)` 接入 `DLSS 5` 的 `Image` 输入口，输出口接往 `眩光 (Glare)` 或 `组输出 / 合成输出`：
   - **推荐（提升空间准确度与动画稳定性）**：在视图层属性中勾选 **Z (深度)** 与 **矢量 (Vector)** 通道，分别连入 `DLSS 5` 节点的 `Depth` 与 `Motion` 输入口。
4. **开启 3D 视口实时预览**：在 3D 视口右上角着色下拉菜单中，将 **合成器 (Compositor)** 设为 **`始终 (Always)`** 或 **`摄像机 (Camera)`**；如需查看实时帧率与推理耗时，在 **视图叠加层 → 文本** 中勾选 **`DLSS 5`**。

---

## 节点参数一览 / Node Parameters

| 分组 / Panel | 参数 / Socket | 说明 / Description |
| :--- | :--- | :--- |
| **输入与主控**<br>Main | `Image` / `Depth` / `Motion` / `Mask` | 主图像输入、可选深度（Z）与运动矢量（Vector）引导、以及 `0..1` 局部/全局混合遮罩 |
| | `Preset` | `Automatic`（310.9+ 默认映射 FP8）、`Original (Honest Tench)`（初代完整模型）、`Optimized (FP8)`（310.9 轻量 FP8 加速模型）、`Preset 3`（预留槽位） |
| | `Style` | `Standard` / `Natural` / `Cinematic` 画面风格 |
| | `Intensity` / `Local Structure` / `Local Tone` | 全局神经渲染强度、局部结构锐度、局部影调对比（软范围 `0.0 ~ 2.0`） |
| | `Model Passes` | 单帧连续迭代次数（`1 ~ 16`，默认 `1`） |
| **皮肤细节**<br>Custom Skin Detail | `Custom Skin Detail` / `Skin Detail` | 启用后覆盖模型默认的皮肤纹理细节强度（软范围 `0.0 ~ 2.0`） |
| **时域稳定**<br>Temporal | `Temporal History` / `Reset History` | 跨连续动画帧保留时域历史，或强制重置历史帧 |
| | `Warmup Frames` | 历史重置时自动预热的迭代帧数（`0 ~ 16`） |
| | `Scene Cut Threshold` | 基于画面平均亮度跳变的自动切镜重置阈值（`0` 为关闭） |
| | `Invert Motion` / `Motion Scale` | 反转运动矢量方向 / 缩放运动矢量幅度 |
| **高级设置**<br>Advanced | `Auto Mask` / `Mask Blend Mode` | 模型内置自动遮罩开关与 `DLSSNR.MaskBlendMode`（310.9+）显式模式选择 |
| | `Preserve HDR` / `Max Brighten Ratio` | 保留超过 `1.0` 的线性高光比例及最大提亮倍率上限 |
| | `Color Strength` | 神经渲染色彩倾向保留度（`1.0` 为完整色彩，`0.0` 为仅应用亮度变化并保留原图色度） |
| | `Pre-Exposure` / `Hide Indicator` | `DLSS.Pre.Exposure` 预曝光系数 / 自动裁剪屏蔽底层 NGX 调试水印 |

---

## 架构与核心源码变更 / Architecture & Modified Files

- [`intern/dlss5_bridge/`](intern/dlss5_bridge/)
  - `include/dlss5_bridge.h` & `intern/dlss5_bridge.cpp`：独立编译为 `blendlss5_nvngx.dll`，封装 D3D12 资源管理与 NGX `Feature 18` 调用，支持多流（视口流与最终渲染流隔离）及 `Preset` / `Style` 变更热重建。
  - `include/dlss5_runtime.hh` & `intern/dlss5_runtime.cc`：静态库 `bf_intern_dlss5_runtime`，负责线程安全动态加载桥接 DLL、规范化用户指定的 `nvngx_dlssnr.dll` 路径，以及维护无锁争用的实时性能统计快照。
- [`source/blender/nodes/composite/nodes/node_composite_dlss5.cc`](source/blender/nodes/composite/nodes/node_composite_dlss5.cc)
  原生 `CompositorNodeDLSS5` 节点声明、OCIO 场景线性/显示空间往返转换、深度与运动矢量转换、HDR 高光/色度保护及 GPU/CPU 合成器结果回写。
- **DNA / RNA / 偏好设置 / 菜单与视图叠层（Overlay HUD）**
  - [`source/blender/blenkernel/BKE_node_legacy_types.hh`](source/blender/blenkernel/BKE_node_legacy_types.hh)、[`source/blender/makesdna/DNA_node_types.h`](source/blender/makesdna/DNA_node_types.h)、[`source/blender/makesrna/intern/rna_nodetree.cc`](source/blender/makesrna/intern/rna_nodetree.cc)、[`source/blender/makesrna/intern/rna_userdef.cc`](source/blender/makesrna/intern/rna_userdef.cc)
  - [`source/blender/makesdna/DNA_view3d_types.h`](source/blender/makesdna/DNA_view3d_types.h)、[`source/blender/makesdna/DNA_space_enums.h`](source/blender/makesdna/DNA_space_enums.h)、[`source/blender/makesrna/intern/rna_space.cc`](source/blender/makesrna/intern/rna_space.cc)
  - [`source/blender/editors/util/ed_draw.cc`](source/blender/editors/util/ed_draw.cc)、[`source/blender/editors/space_view3d/view3d_draw.cc`](source/blender/editors/space_view3d/view3d_draw.cc)、[`source/blender/editors/space_image/space_image.cc`](source/blender/editors/space_image/space_image.cc)、[`source/blender/editors/space_node/node_draw.cc`](source/blender/editors/space_node/node_draw.cc)
  - [`scripts/startup/bl_ui/node_add_menu_compositor.py`](scripts/startup/bl_ui/node_add_menu_compositor.py)、[`scripts/startup/bl_ui/space_userpref.py`](scripts/startup/bl_ui/space_userpref.py)、[`scripts/startup/bl_ui/space_view3d.py`](scripts/startup/bl_ui/space_view3d.py)、[`scripts/startup/bl_ui/space_image.py`](scripts/startup/bl_ui/space_image.py)、[`scripts/startup/bl_ui/space_node.py`](scripts/startup/bl_ui/space_node.py)

---

## 从源码编译 (Windows x64) / Building from Source

### 环境准备 / Prerequisites
1. **Visual Studio 2022**（勾选“使用 C++ 的桌面开发”，含内置 CMake 与 Ninja）
2. **Git**（含 Git LFS，用于拉取 Blender 官方 Windows 预编译依赖库）
3. **可选 GPU SDK**：
   - NVIDIA [OptiX 8.0+ Headers (`NVIDIA/optix-dev`)](https://github.com/NVIDIA/optix-dev)（启用 Cycles OptiX 支持）
   - NVIDIA [DLSS SDK Headers (`NVIDIA/DLSS`)](https://github.com/NVIDIA/DLSS)（启用 Cycles DLSS Ray Reconstruction 支持）
   - NVIDIA CUDA Toolkit 12.8+（如需从源码重新编译 Cycles `.cubin` / `.ptx` 显卡内核）

### 编译步骤 / Build Steps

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

## 开源许可与声明 / License & Disclaimer

- 本项目基于 [Blender](https://www.blender.org/) 修改，整体遵循 **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** 开源许可证：
  - 完整 GPL-3.0 许可证文本见根目录 [`LICENSE`](LICENSE) 及 [`doc/license/GPL3-license.txt`](doc/license/GPL3-license.txt)；
  - Blender 上游许可说明见 [`COPYING`](COPYING) 与 [`doc/license/`](doc/license/)；
  - 第三方依赖库许可汇总见 [`release/license/license.md`](release/license/license.md)。
- **免责声明**：本项目为非官方社区开源分支，与 Blender Foundation 及 NVIDIA Corporation 无隶属关系。NVIDIA、GeForce、OptiX 与 DLSS 均为 NVIDIA Corporation 的注册商标；本仓库不分发任何 NVIDIA 闭源二进制文件（如 `nvngx_dlssnr.dll`）。
