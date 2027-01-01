/*
 * modules_lazy.c - Module layout table for the GALVAN (Unreal Engine 5.6, Win64, D3D11) Lazy JIT build.
 * Loads the game's PE modules from the user's own PC copy at runtime. All DLLs link at 0x180000000 and get relocated.
 * Optional DLLs missing from the game folder are skipped; only the executable is required.
 */
#ifdef W64_LAZY_JIT
#include "w64_gen.h"

static const uint32_t k_zero_disp = 0;

const w64_modspec_t w64_modspecs[] = {
    { "Galvan-Win64-Shipping", "Galvan/Binaries/Win64/Galvan-Win64-Shipping.exe", 0x140000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "tbb12", "Galvan/Binaries/Win64/tbb12.dll", 0x197000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "tbbmalloc", "Galvan/Binaries/Win64/tbbmalloc.dll", 0x198000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "libogg_64", "Engine/Binaries/ThirdParty/Ogg/Win64/VS2015/libogg_64.dll", 0x18e000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "libvorbis_64", "Engine/Binaries/ThirdParty/Vorbis/Win64/VS2015/libvorbis_64.dll", 0x191000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "libvorbisfile_64", "Engine/Binaries/ThirdParty/Vorbis/Win64/VS2015/libvorbisfile_64.dll", 0x193000000ull, NULL, &k_zero_disp, NULL, 0 },
    /* only with a mod loader (hooks.c); last: the others keep their places */
    { "UE4SS", "Galvan/Binaries/Win64/ue4ss/UE4SS.dll", 0x1a0000000ull, NULL, &k_zero_disp, NULL, 0 },
};

const int w64_nmodspecs = (int)(sizeof(w64_modspecs) / sizeof(w64_modspecs[0]));
#endif /* W64_LAZY_JIT */
