cmake_minimum_required(VERSION 3.18)
project(sparta_hitboxes_mm LANGUAGES CXX)

set(REHLDS_ROOT "" CACHE PATH "ReHLDS checkout (API 3.15 headers)")
set(REAPI_SDK_ROOT "" CACHE PATH "Folder containing the ReAPI cssdk and metamod build headers")
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "GoldSrc requires a 32-bit build. Use -A Win32 or a Linux i386 toolchain.")
endif()
if(NOT EXISTS "${REHLDS_ROOT}/rehlds/public/rehlds/rehlds_interfaces.h" OR
   NOT EXISTS "${REAPI_SDK_ROOT}/cssdk/dlls/extdll.h" OR
   NOT EXISTS "${REAPI_SDK_ROOT}/metamod/meta_api.h")
  message(FATAL_ERROR "Set REHLDS_ROOT and REAPI_SDK_ROOT to the SDK trees described in README.md.")
endif()

# The public engine API includes the complete IGameClient vtable. The ReAPI
# headers traditionally ship a prefix of that vtable. Select only these two
# headers from ReHLDS so it doesn't replace the Metamod engine/DLL ABI headers.
set(sdk_overlay "${CMAKE_CURRENT_BINARY_DIR}/sdk")
foreach(h rehlds_api.h rehlds_interfaces.h)
  configure_file("${REHLDS_ROOT}/rehlds/public/rehlds/${h}" "${sdk_overlay}/${h}" COPYONLY)
endforeach()
set(sdk "${REAPI_SDK_ROOT}/cssdk")
add_library(sparta_hitboxes_mm SHARED module.cpp)
target_compile_features(sparta_hitboxes_mm PRIVATE cxx_std_17)
target_include_directories(sparta_hitboxes_mm SYSTEM PRIVATE
  "${sdk_overlay}" "${REAPI_SDK_ROOT}/metamod" "${sdk}"
  "${sdk}/common" "${sdk}/dlls" "${sdk}/engine" "${sdk}/game_shared" "${sdk}/pm_shared" "${sdk}/public")
set_target_properties(sparta_hitboxes_mm PROPERTIES PREFIX "" CXX_EXTENSIONS OFF)
if(MSVC)
  target_compile_definitions(sparta_hitboxes_mm PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_compile_options(sparta_hitboxes_mm PRIVATE /W3 /utf-8 /wd4828)
  target_link_options(sparta_hitboxes_mm PRIVATE /EXPORT:GiveFnptrsToDll=_GiveFnptrsToDll@8)
  set_property(TARGET sparta_hitboxes_mm PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  target_compile_options(sparta_hitboxes_mm PRIVATE -Wall -Wextra -Wno-write-strings)
  target_link_libraries(sparta_hitboxes_mm PRIVATE dl)
  set_target_properties(sparta_hitboxes_mm PROPERTIES OUTPUT_NAME "sparta_hitboxes_mm_i386" CXX_VISIBILITY_PRESET hidden)
endif()
