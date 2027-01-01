cmake_minimum_required(VERSION 3.20)
project(GlassDock LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(GlassDock WIN32
  src/main.cpp src/dock.cpp src/panel.cpp src/gfx.cpp src/apps.cpp src/system.cpp src/tray.cpp src/flyout.cpp src/input.cpp src/genie.cpp src/icons.cpp src/resources.rc)

target_compile_definitions(GlassDock PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(GlassDock PRIVATE
  gdiplus dwmapi shell32 shlwapi ole32 oleaut32 uuid propsys wlanapi wbemuuid dxva2 advapi32 gdi32 user32 bthprops)

if(MSVC)
  # Visual Studio embeds the manifest itself.
  target_sources(GlassDock PRIVATE src/app.manifest)
  target_compile_options(GlassDock PRIVATE /W3 /utf-8)
else()
  target_sources(GlassDock PRIVATE src/app.rc)
  target_compile_options(GlassDock PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-cast-function-type -fno-devirtualize)
  target_link_options(GlassDock PRIVATE -municode -static)
endif()
