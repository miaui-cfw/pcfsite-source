// PCF7 — RG35XX: lo que exportan los fuentes con SDL3 que no se compilan aquí (main.cpp, dsound, dmusic, video)
#include "plat.h"

// ole32.cpp: las clases COM de DirectShow (video.cpp) y DirectMusic (dmusic.cpp) no existen en los juegos de DOS
u32 video_create(u32, u32) { return 0; }
u32 dmusic_create(u32, u32) { return 0; }
