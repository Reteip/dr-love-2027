# PlatformIO post-script: write build_output/factory/<env>.factory.bin, a single image with
# bootloader, partition table, boot_app0 and app that can be flashed at offset 0 (web installer).
Import("env")  # noqa: F821  (provided by PlatformIO/SCons)
import os

def merge_factory(source, target, env):
    images = [(env.subst("$ESP32_APP_OFFSET"), str(target[0]))]
    images += [(off, env.subst(img)) for off, img in env.get("FLASH_EXTRA_IMAGES", [])]
    images.sort(key=lambda i: int(i[0], 16))
    out_dir = os.path.join(env.subst("$PROJECT_DIR"), "build_output", "factory")
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, env.subst("$PIOENV") + ".factory.bin")
    parts = " ".join(f'{off} "{img}"' for off, img in images)
    cmd = (f'"$PYTHONEXE" "$OBJCOPY" --chip {env.BoardConfig().get("build.mcu")} merge_bin '
           f'--flash_mode keep --flash_freq keep --flash_size keep -o "{out}" {parts}')
    if env.Execute(cmd):
        env.Exit(1)
    print(f"factory image: {out}")

env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_factory)  # noqa: F821
