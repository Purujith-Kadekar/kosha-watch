Shine 3.1.1 (https://github.com/toots/shine, tag 3.1.1), fixed-point MP3 encoder, library sources only.
Licence: GNU Library General Public License v2 (LGPL), see COPYING.
Local changes (WatchOS): the encoder's two allocations go through shine_alloc() (PSRAM, zeroed);
<malloc.h> -> <stdlib.h>; #pragma once in huffman.h; two undefined shifts fixed (bitstream.c, l3subband.c); line endings normalised. Built from src/services/mp3_shine.cpp.
