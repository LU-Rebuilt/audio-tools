// The one file that holds miniaudio and stb_vorbis. miniaudio reads Ogg Vorbis through
// stb_vorbis when it finds its declarations first.
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio_config.h"

#undef STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>
