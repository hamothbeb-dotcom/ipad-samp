cmake_minimum_required(VERSION 3.21)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
project(ipadcef CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CEF binary distribution (32-bit) diekstrak ke third_party/cef oleh workflow
set(CEF_ROOT "${CMAKE_SOURCE_DIR}/third_party/cef")
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
add_subdirectory(${CEF_LIBCEF_DLL_WRAPPER_PATH} libcef_dll_wrapper)
ADD_LOGICAL_TARGET("libcef_lib" "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")

set(IPAD_DEFS WIN32 _WINDOWS UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)

# ASI utama (di-load game)
add_library(ipadcef SHARED src/main.cpp)
target_include_directories(ipadcef PRIVATE ${CEF_ROOT})
target_compile_definitions(ipadcef PRIVATE ${IPAD_DEFS})
target_compile_options(ipadcef PRIVATE /utf-8)
target_link_libraries(ipadcef PRIVATE libcef_dll_wrapper libcef_lib ${CEF_STANDARD_LIBS} d3d9 delayimp)
target_link_options(ipadcef PRIVATE /DELAYLOAD:libcef.dll)
set_target_properties(ipadcef PROPERTIES PREFIX "" SUFFIX ".asi")

# Proses anak CEF
add_executable(ipadcef_helper WIN32 src/helper.cpp)
target_include_directories(ipadcef_helper PRIVATE ${CEF_ROOT})
target_compile_definitions(ipadcef_helper PRIVATE ${IPAD_DEFS})
target_compile_options(ipadcef_helper PRIVATE /utf-8)
target_link_libraries(ipadcef_helper PRIVATE libcef_dll_wrapper libcef_lib ${CEF_STANDARD_LIBS})
