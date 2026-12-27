# `pio run -e watchos -t flashmodel` : write models/srmodels_hiesp.bin to the `model` partition (0xA20000).
import os
Import("env")

image = os.path.join(env.subst("$PROJECT_DIR"), "models", "srmodels_hiesp.bin")
esptool = os.path.join(env.PioPlatform().get_package_dir("tool-esptoolpy"), "esptool.py")

def flash_model(*args, **kwargs):
    env.AutodetectUploadPort()
    return env.Execute(f'"$PYTHONEXE" "{esptool}" --chip esp32s3 --port "$UPLOAD_PORT" --baud $UPLOAD_SPEED '
                       f'write_flash 0xA20000 "{image}"')

env.AddCustomTarget("flashmodel", None, flash_model, title="Flash wake-word model", always_build=True)
