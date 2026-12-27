# Agent B, Phase 1: "only my voice" (24 Dec 2026)

## Verdict
**Feasible enough to try on your voice; not proven reliable.** Best candidate: Espressif's tiny speaker model, weights
recovered from its ESP32-P4 file and re-quantised for the S3. No recordings of you were available, nothing ran on a
watch, and Phase 2 has NOT been started. This is a convenience check, not a secret: a recording can pass it.

## What changed
Only new files under `tools/speaker_eval/`. No firmware file, partition table or interface was changed.

## Candidates
| Candidate | S3? | Size | Licence | Evidence / verdict |
|---|---|---|---|---|
| espressif/speaker_verification 0.3.2 [1] | Not officially (S31, P4). Re-quantised here: exports for esp32s3 | P4 file 2.84 MB (3 s); my S3 export 1.88 MB int8, 1.91 MB w8a16 | MIT | **Candidate.** EER 4.51% at 3 s on VoxCeleb1 is Espressif's claim for P4 |
| WeSpeaker CAM++ / ResNet34-LM, 3D-Speaker CAM++, NeMo TitaNet-S [2] | Not converted | 26-40 MB float ONNX, 6.6-10 M parameters | Model licences not checked | Accurate on PC; too big for the 2 MB partition even at 8 bit |
| MFCC + DTW (no network) | Likely (not built) | very small | own code | Fails in noise. Rejected |
| Strg-Alt-Entf-0x00/esp-idf-speaker-recognition [3] | No, P4 only | 1.79 MB small profile | PolyForm Noncommercial | Its accuracy figures not reproduced. Rejected |
| sreekarseera/tinyml-voice-recognition [4] | Builds for S3 per its CI | small | No reuse licence | Label classifier, not a verifier; synthetic tones only. Rejected |
| Edge Impulse owner-vs-others | Possible | - | - | Not a pretrained verifier and uploads voice to their cloud. Not tested; needs your approval |

Links: [1] https://components.espressif.com/components/espressif/speaker_verification
(source: https://github.com/espressif/esp-dl commit 47a0f589602058b89c4e6906fed937858c8a4f3d)
[2] https://github.com/k2-fsa/sherpa-onnx/releases/tag/speaker-recongition-models (checksums in fetch.sh)
[3] https://github.com/Strg-Alt-Entf-0x00/esp-idf-speaker-recognition (commit cd005139)
[4] https://github.com/sreekarseera/tinyml-voice-recognition (commit da9318e4)
Test audio: https://github.com/soerenab/AudioMNIST (MIT).

## How it was measured
24 speakers, fixed digit sequences ("7 1" = about 1.2 s stands in for "Hi ESP"), 5 enrolment samples, 15 tests per
speaker: 360 genuine and 8280 impostor trials (DTW: 1656 impostor trials). One threshold for everyone.
**Optimistic:** enrolment and test come from similar recording conditions, not your mic, not "Hi ESP".
Noise is added digitally to the test audio only. "Replay" is a SIMULATION (band-pass, synthetic room, light noise).
The rebuild from the P4 file could not be compared with Espressif's output (the file has no test vector).

### S3 quantisation, 1.2 s phrase, tiled to 1.48 s
Threshold set for 1% false accepts on clean audio, then held fixed. Cells: owner locked out / other person let in.

| Variant | Clean EER | Clean | White 20 dB | White 10 dB | Babble 10 dB | Replayed owner ACCEPTED |
|---|---|---|---|---|---|---|
| float | 0.3% | 0 / 1.0% | 1 / 0.7% | 44 / 0.2% | 22 / 0.0% | 81% |
| int8 | 0.6% | 1 / 1.0% | 18 / 0.2% | 93 / 0.0% | 37 / 0.2% | 53% |
| int8 + noisy enrolment | 0.6% | 1 / 1.0% | 1 / 0.8% | 37 / 0.1% | 22 / 0.3% | 65% |
| w8a16 | 0.3% | 0 / 1.0% | 11 / 0.9% | 73 / 0.4% | 64 / 0.0% | 51% |
| w8a16 + noisy enrolment | 0.3% | 0 / 1.0% | 0 / 4.4% | 6 / 5.0% | 32 / 0.3% | 68% |

Noisy enrolment = each of the 5 samples also added with white and babble noise at 15 dB.
**Loud noise is the weak point:** expect to fall back on retrying. Lower replay acceptance in some rows reflects a
stricter or weaker match, not replay detection. There is none.

### Phrase length (float rebuild, zero-padded to 3 s, PC): equal error rate
| Phrase | Clean | White 20 dB | White 10 dB | Babble 10 dB | MFCC+DTW clean / babble |
|---|---|---|---|---|---|
| 0.6 s | 0.07% | 2.2% | 13.1% | 4.4% | 3.6% / 11.4% |
| 1.2 s | 0.01% | 0.8% | 6.1% | 1.9% | 0.8% / 9.7% |
| 2.5 s | 0.0% | 0.2% | 1.7% | 0.9% | 0.3% / 6.4% |
| 3.7 s (first 3 s used) | 0.0% | 0.0% | 1.9% | 0.8% | 0.0% / 4.2% |
All models and conditions: `results/pc_models.jsonl`. A longer passphrase is the fallback if "Hi ESP" fails on your voice.

## Cost on the watch (estimates except flash)
- **Flash:** 1,907,840 B (w8a16). `wn9_hiesp` is 290,982 B (esp-sr 5233ce75). Together 2,198,822 B, which is **101,670 B
  over the 2,097,152 B `model` partition**, before packing overhead. Proposal: keep the table, put the speaker model in
  the unused `media` partition (11.8 MB). ESP-DL (source read, not run) finds any data partition by label, but its partition mode maps all 11.8 MB and
  aborts if that fails. Phase 2 should map only the model's bytes itself and pass ESP-DL the pointer.
- **Latency:** about 106 M multiply-accumulates. Scaled from Espressif's S3 face model (0.46 GFLOPs, about 250 ms), the
  network is about 0.1-0.25 s; with features, allow 0.2-0.5 s. Not measured.
- **PSRAM:** allow about 2.5 MB while verifying (model copy plus working buffers). Not measured.
- **Internal static RAM:** should barely change if buffers go to PSRAM. Not measured (limit 115,000 B).

## Tested / not tested
- `tools/os_harness/run_all.sh` suites with LVGL 9.2.2: all pass (run in groups because of a time limit here).
- `pio run` for watchos, ux, waveshare-amoled-206: NOT run (PlatformIO registry unreachable). No build inputs changed.
- `fetch.sh`: completed from an empty folder over several resumed runs (partial-download bug fixed);
  the 1.2 s `esp:tile` clean result then matched exactly. `evaluate_owner.py`: run on stand-in audio.
- Not tested: anything on hardware, your voice, "Hi ESP", the ES7210 mic, real replay, ESP-DL loading the S3 file.

## Your next steps
1. Record WAV files (layout at the top of `evaluate_owner.py`): you saying "Hi ESP" 20+ times over 2-3 days, some with
   noise; 3-5 consenting people, about 10 each; a few real replays. A phone is fine for a first look; recordings from the
   watch mic are needed before choosing a threshold.
2. From the repo root: `git apply agent_b_phase1.patch`, then in `tools/speaker_eval`: `pip install -r requirements.txt`,
   `./fetch.sh`, `python3 evaluate_owner.py recordings float` (then `int8`, `w8a16`; these need torch and esp-ppq 1.3.18).
   Or upload the recordings and I will run it.
3. Decide: proceed to Phase 2, and is the `media` partition acceptable. No flashing is needed for Phase 1.

## For Agents A and C
- **A:** pass the verifier 16 kHz PCM trimmed to the spoken phrase, not the whole 8 s window. `score()` may take up to
  0.5 s (estimate), so run it in the listening task, not the UI loop.
- **C:** `OsUnlockChain` runs voice BEFORE the PIN and `submitPin()` marks the watch unlocked at once. PIN-first needs both
  changed: a correct PIN starts listening, and only voice acceptance calls `markUnlocked()`. Decide with the owner what
  happens when voice fails (retry, or stay locked), since a hard requirement can lock the owner out in noise.
- Shared interface: unchanged.
