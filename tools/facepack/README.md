# facepack

    make
    ./facepack /path/to/SD/FACES/*/          # or a single face.json

`OK` means the firmware's parser accepts the pack. `warning:` lines are packs that load but draw wrongly.
The exit code is 1 if any pack is rejected. Format reference: `docs/FACES.md`.
