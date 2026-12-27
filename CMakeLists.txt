cmake_minimum_required(VERSION 3.22)
project(RedstoneTweaks CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
  preloader-android
  GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
  GIT_TAG 0.2.3
)
FetchContent_MakeAvailable(preloader-android)

add_library(RedstoneTweaks SHARED src/main.cpp)
target_compile_options(RedstoneTweaks PRIVATE
  -O2 -fvisibility=hidden -fvisibility-inlines-hidden
  -ffunction-sections -fdata-sections)
target_link_options(RedstoneTweaks PRIVATE -Wl,--gc-sections)
target_link_libraries(RedstoneTweaks PRIVATE preloader log dl)
