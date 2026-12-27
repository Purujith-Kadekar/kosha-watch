# helix_mp3

The Helix fixed-point MP3 decoder by RealNetworks, as packaged in
github.com/pschatzmann/arduino-libhelix (src/libhelix-mp3), commit 1c98fa0.

**Licence: RealNetworks Public Source License 1.0 (RPSL.txt), or the RealNetworks Community Source License
(RCSL.txt).** It is not MIT/BSD: if you distribute firmware containing it, read RPSL.txt first (among other things it
asks you to publish changes to the Helix files).

The decoder .c/.h files are unmodified. Added here: CMakeLists.txt, this file, and utils/helix_memory.h (which replaces
the upstream C++ allocator header of the same name so the decoder state is allocated in PSRAM).
