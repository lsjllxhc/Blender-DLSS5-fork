# SPDX-FileCopyrightText: 2026 Blender Authors
#
# SPDX-License-Identifier: GPL-3.0-or-later

set(INC
  PUBLIC include
)

set(INC_SYS
)

set(SRC
  intern/dlss5_runtime.cc

  include/dlss5_bridge.h
  include/dlss5_runtime.hh
)

set(LIB
)

blender_add_lib(bf_intern_dlss5_runtime "${SRC}" "${INC}" "${INC_SYS}" "${LIB}")
add_library(bf::intern::dlss5_runtime ALIAS bf_intern_dlss5_runtime)

if(WIN32)
  # Built as a standalone DLL named `blendlss5_nvngx.dll`: NVIDIA's nvngx_dlssnr.dll
  # verifies that calls return into a module whose filename contains "nvngx.dll".
  set(BRIDGE_SRC
    intern/dlss5_bridge.cpp
    include/dlss5_bridge.h
  )

  add_library(blendlss5_nvngx SHARED "${BRIDGE_SRC}")
  target_include_directories(blendlss5_nvngx PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_link_libraries(blendlss5_nvngx PRIVATE d3d12 dxgi)
  set_target_properties(blendlss5_nvngx PROPERTIES
    OUTPUT_NAME "blendlss5_nvngx"
    PREFIX ""
  )
  blender_source_group(blendlss5_nvngx "${BRIDGE_SRC}")
endif()
