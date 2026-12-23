set(CMAKE_C_COMPILER clang-18 CACHE STRING "")
set(CMAKE_CXX_COMPILER clang++-18 CACHE STRING "")
include("$ENV{VCPKG_ROOT}/scripts/toolchains/linux.cmake")
