# Helix fixed-point MP3 decoder (RealNetworks RPSL 1.0 / RCSL 1.0, see LICENSE.txt). See README.md.
idf_component_register(
    SRCS bitstream.c buffers.c dct32.c dequant.c dqchan.c huffman.c hufftabs.c imdct.c mp3dec.c mp3tabs.c
         polyphase.c scalfact.c stproc.c subband.c trigtabs.c
    INCLUDE_DIRS "."
)
target_compile_options(${COMPONENT_LIB} PRIVATE -w)
