set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# Set the LLVM_MINGW_ROOT environment variable to your llvm-mingw install
# root (the folder that contains bin/clang and bin/clang++), e.g.:
#   LLVM_MINGW_ROOT=$HOME/llvm-mingw cmake -DCMAKE_TOOLCHAIN_FILE=switch-toolchain.cmake ...
# Defaults to the standard /opt/llvm-mingw location.
if(DEFINED ENV{LLVM_MINGW_ROOT} AND NOT "$ENV{LLVM_MINGW_ROOT}" STREQUAL "")
  set(PS2_LLVM "$ENV{LLVM_MINGW_ROOT}/bin")
else()
  set(PS2_LLVM "/opt/llvm-mingw/bin")
endif()
set(CMAKE_C_COMPILER "${PS2_LLVM}/clang")
set(CMAKE_CXX_COMPILER "${PS2_LLVM}/clang++")
set(DKA64 "/opt/devkitpro/devkitA64")
set(PS2_TARGET_FLAGS "--target=aarch64-none-elf --sysroot=${DKA64}/aarch64-none-elf -I${DKA64}/aarch64-none-elf/include/c++/16.1.0 -I${DKA64}/aarch64-none-elf/include/c++/16.1.0/aarch64-none-elf -I${DKA64}/aarch64-none-elf/include -Wno-invalid-constexpr -DPS2_NO_LIVE=1 -DPS2_CONFIG_FILE=1 -DPS2_SOFT_TLS=1 -fPIE")
set(CMAKE_C_FLAGS_INIT "${PS2_TARGET_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${PS2_TARGET_FLAGS}")
set(CMAKE_FIND_ROOT_PATH "${DKA64}/aarch64-none-elf" "/opt/devkitpro/libnx")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
