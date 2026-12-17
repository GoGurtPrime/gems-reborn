# The Windows application and its audio/MIDI layer.  Windows only.
if(NOT WIN32)
  return()
endif()

enable_language(CXX)
set(CMAKE_CXX_STANDARD 17)

# engine: the machine plus WASAPI output; midi: winmm input and the GEMS mapping
add_library(gemswin STATIC
  platform/win/engine.c platform/win/resample.c platform/win/midi.c)
target_link_libraries(gemswin PUBLIC gemscore ole32 avrt winmm)

# gemsplay --play
target_link_libraries(gemsplay PRIVATE gemswin)
target_compile_definitions(gemsplay PRIVATE GEMSPLAY_LIVE)

# bank replacement and resampler checks (no audio device needed)
add_executable(test_live tests/test_live.c)
target_link_libraries(test_live PRIVATE gemswin)
if(GEMS_KIT)
  add_test(NAME live COMMAND test_live ${GEMS_KIT})
endif()

add_library(imgui STATIC
  third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp
  third_party/imgui/backends/imgui_impl_win32.cpp third_party/imgui/backends/imgui_impl_dx11.cpp)
target_include_directories(imgui PUBLIC third_party/imgui)

# One .cpp per panel: dropping a new file into app/panels/ is enough (re-run cmake).
file(GLOB GEMS_PANELS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/app/panels/*.cpp)
add_executable(gems
  app/main.cpp app/app.cpp app/project.cpp app/kit.cpp app/png.cpp app/selftest.cpp app/selftest_envsmp.cpp app/theme.cpp app/ui.cpp
  ${GEMS_PANELS})
target_include_directories(gems PRIVATE app)
target_link_libraries(gems PRIVATE gemswin gemsformats imgui d3d11 dxgi shell32 ole32 dwmapi)
if(MSVC)
  target_compile_options(gems PRIVATE /utf-8)
endif()
