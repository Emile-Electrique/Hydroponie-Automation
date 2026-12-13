"""PlatformIO post-build script: verifies the application image fits its OTA
slot with margin, and records the measurement.

Fails the build when firmware.bin is larger than the app0 partition declared
in board_build.partitions. Warns when less than 10 % of the slot stays free,
because every later OTA image must also fit the same slot size.

Writes $BUILD_DIR/size_report.json with the measured numbers.
"""

import json
import os
import sys

Import("env")  # noqa: F821  (provided by SCons)

WARN_FREE_FRACTION = 0.10


def parse_size(text):
    text = text.strip()
    multiplier = 1
    if text[-1:] in ("K", "k"):
        multiplier, text = 1024, text[:-1]
    elif text[-1:] in ("M", "m"):
        multiplier, text = 1024 * 1024, text[:-1]
    return int(text, 0) * multiplier


def read_partitions(csv_path):
    rows = {}
    with open(csv_path, "r", encoding="utf-8") as handle:
        for line in handle:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            cols = [c.strip() for c in line.split(",")]
            if len(cols) < 5:
                continue
            rows[cols[0]] = {
                "type": cols[1],
                "subtype": cols[2],
                "offset": parse_size(cols[3]),
                "size": parse_size(cols[4]),
            }
    return rows


def check(source, target, env):
    image = str(target[0])
    image_size = os.path.getsize(image)
    csv_rel = env.GetProjectOption("board_build.partitions")
    csv_path = os.path.join(env.subst("$PROJECT_DIR"), csv_rel)
    parts = read_partitions(csv_path)
    if "app0" not in parts:
        sys.stderr.write("check_app_size: no app0 partition in %s\n" % csv_rel)
        env.Exit(1)
    slot = parts["app0"]["size"]
    free = slot - image_size
    report = {
        "env": env["PIOENV"],
        "image": os.path.basename(image),
        "image_bytes": image_size,
        "app_slot_bytes": slot,
        "free_bytes": free,
        "free_fraction": round(float(free) / slot, 4),
        "partitions": parts,
    }
    with open(os.path.join(env.subst("$BUILD_DIR"), "size_report.json"), "w") as handle:
        json.dump(report, handle, indent=2, sort_keys=True)
    print(
        "check_app_size: image %d bytes, app slot %d bytes, free %d bytes (%.1f %%)"
        % (image_size, slot, free, 100.0 * free / slot)
    )
    if free < 0:
        sys.stderr.write("check_app_size: IMAGE DOES NOT FIT the app partition\n")
        env.Exit(1)
    if free < slot * WARN_FREE_FRACTION:
        print("check_app_size: WARNING less than 10 %% of the OTA slot remains free")


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", check)  # noqa: F821
