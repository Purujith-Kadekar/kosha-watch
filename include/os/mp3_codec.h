#pragma once
// mp3_codec.h - MP3 encode (Shine, LGPL) for voice notes. DECODING: everyone uses include/minimp3.h
// (CC0); its implementation is compiled once, in src/services/mp3_codec.cpp (MINIMP3_ONLY_MP3).
// Do not define MINIMP3_IMPLEMENTATION anywhere else. mp3dec_decode_frame() needs ~16 KB of stack.
#include <stdint.h>
#include <stddef.h>

#define OS_MP3_KBPS          32
#define OS_MP3_FRAME_SAMPLES 576      // MPEG-2 layer III at 16 kHz mono (36 ms)
#define OS_MP3_FRAME_BYTES   144      // constant: 72 * 32000 / 16000, no padding
#define OS_MP3_DELAY         1057     // encoder + decoder delay in samples (measured against ffmpeg)
// Silent frames to append after the last (padded) data frame: the last one may be cut by Shine's word
// buffer, and the remaining ones must still cover OS_MP3_DELAY.
#define OS_MP3_TAIL_FRAMES   3

struct Mp3Encoder;
Mp3Encoder*    mp3enc_open(int sampleRate);                       // nullptr: out of memory / bad rate
// Encodes exactly OS_MP3_FRAME_SAMPLES samples. The bytes are valid until the next call and may be
// 0..a few more than one frame (Shine emits 32-bit words).
const uint8_t* mp3enc_frame(Mp3Encoder* e, int16_t* pcm, int* n);
void           mp3enc_close(Mp3Encoder* e);
size_t         mp3enc_ram_bytes();                                 // bytes allocated by the encoder
void           mp3enc_ram_reset();                                 // used by mp3enc_open()
uint64_t       mp3_micros();                                       // for the CPU-use log
