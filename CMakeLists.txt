cmake_minimum_required(VERSION 3.20)
project(InputHistory CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# 静态链接 C/C++ 运行库：单个 exe，不依赖 VC++ 运行库
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(InputHistory WIN32 src/main.cpp src/app.rc)
target_compile_definitions(InputHistory PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(InputHistory PRIVATE ole32 oleaut32 uuid user32 shell32 gdi32 wtsapi32 userenv advapi32 comctl32)

if(MSVC)
  target_compile_options(InputHistory PRIVATE /utf-8 /W3 /O2)
  # manifest 已在 app.rc 里，关掉链接器自动生成的那份，避免重复
  target_link_options(InputHistory PRIVATE /MANIFEST:NO)
else()
  target_link_options(InputHistory PRIVATE -municode -s)
endif()
