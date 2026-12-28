// The FLAC decoder's code (third_party/dr_flac), in a file of its own so its warnings can be turned off.
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#pragma warning(push, 0)
#include <dr_flac.h>
#pragma warning(pop)
