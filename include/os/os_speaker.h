#pragma once
// os_speaker.h — speaker verification seam for voice unlock. Implemented by the speaker-model port; faked in tests.
#include <stdint.h>
#include <stddef.h>

struct OsSpeakerVerifier {
  virtual ~OsSpeakerVerifier() {}
  virtual bool enrolled() = 0;
  virtual float score(const int16_t* pcm16k, size_t samples) = 0;        // the audio that contained "Hi ESP"
  virtual float threshold() = 0;
  virtual bool enrollSample(const int16_t* pcm16k, size_t samples) = 0;  // false = too quiet/noisy/short
  virtual bool finishEnrollment() = 0;
  virtual void erase() = 0;                                              // also discards a half-finished enrolment
};
