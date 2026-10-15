# BC3's standard hashes and arithmetic are implemented locally. The elliptic
# curve operations reuse the secp256k1 subtree already required by Core.
include(CheckCXXSourceCompiles)
check_cxx_source_compiles("int main() { static_assert(sizeof(void*) == 8); unsigned __int128 x=0; return int(x); }" BC3_HAS_UINT128)
if(NOT BC3_HAS_UINT128)
  message(FATAL_ERROR "BC3 currently requires a 64-bit GCC/Clang-compatible compiler with unsigned __int128")
endif()
add_library(bitcoin_bc3 STATIC EXCLUDE_FROM_ALL mix.cpp hash.cpp standard_hashes.cpp)
target_include_directories(bitcoin_bc3 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(bitcoin_bc3 PRIVATE core_interface secp256k1)
# Local arithmetic benefits materially from inlining at -O3; no host-specific
# instructions are selected by this target, preserving portable binaries.
# target_compile_options(bitcoin_bc3 PRIVATE $<$<CONFIG:Release>:-O3> $<$<CONFIG:RelWithDebInfo>:-O3>)
# ########
# Honor the project's selected optimization level. No override of a release builder's -O2 with a target-local -O3.
