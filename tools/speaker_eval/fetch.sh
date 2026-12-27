#!/bin/sh
# Downloads exact versions into ./deps (not committed). Needs git, curl, pip, gcc.
set -e
cd "$(dirname "$0")"; mkdir -p deps/models deps/ppq; cd deps
[ -d esp-dl ] || { git clone -q --filter=blob:none https://github.com/espressif/esp-dl.git; git -C esp-dl checkout -q 47a0f589602058b89c4e6906fed937858c8a4f3d; }
pip download -q --no-deps esp-ppq==1.3.18 -d . && python3 -m zipfile -e esp_ppq-1.3.18-py3-none-any.whl ppq
B=https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-recongition-models
while read -r sum f; do [ -f "models/$f" ] || { curl -sfL -o "models/$f.part" "$B/$f" && mv "models/$f.part" "models/$f"; }; echo "$sum  models/$f" | sha256sum -c -; done <<'SUMS'
98daf9bcf1c8abf3db374fec4c27a5eda7c58705bb3f180d057b085a72a88bb5  3dspeaker_speech_campplus_sv_en_voxceleb_16k.onnx
ad4a1802485d8b34c722d2a9d04249662f2ece5d28a7a039063ca22f515a789e  nemo_en_titanet_small.onnx
00eddc01af58afef93d870df1138e41711619b4b7c1c505b48106ee003daa833  wespeaker_en_voxceleb_CAM++.onnx
ce2c5db3fb2c438f1d58de35577c951bc27ea0d41ef74968de4a480a1a59e39b  wespeaker_en_voxceleb_resnet34_LM.onnx
SUMS
gcc -O3 -shared -fPIC ../dtw.c -o libdtw.so -lm
for s in $(seq -w 1 32); do mkdir -p amn/$s; for d in 7 1 3 9 0 5; do for r in $(seq 0 19); do
  f=amn/$s/${d}_${s}_${r}.wav
  [ -s $f ] || { curl -sf --retry 3 -o $f.part https://raw.githubusercontent.com/soerenab/AudioMNIST/630d7dab4c040882834de6fa21baf9a60372accd/data/$s/${d}_${s}_${r}.wav && mv $f.part $f; }
done; done; done
