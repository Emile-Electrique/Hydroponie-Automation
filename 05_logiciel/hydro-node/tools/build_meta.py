"""PlatformIO pre-build script: stamps a build identifier into the firmware.

HYDRO_BUILD_ID = <UTC yyyymmddHHMM>-<8 hex digest of the sources>

The digest covers src/, lib/hydro_core/src/ and web/ (generated files
excluded), so two images built from different sources never share an id even
within the same minute. The id appears in /meta, /health, every record and the
boot event. It is 21 characters, below the 23-character wire limit.
"""

import datetime
import hashlib
import os

Import("env")  # noqa: F821  (provided by SCons)

PROJECT = env.subst("$PROJECT_DIR")  # noqa: F821
SOURCE_DIRS = ("src", os.path.join("lib", "hydro_core", "src"), "web")
EXCLUDED_DIRS = {"generated", ".pio", "__pycache__"}


def source_digest():
    digest = hashlib.sha256()
    for sub in SOURCE_DIRS:
        base = os.path.join(PROJECT, sub)
        if not os.path.isdir(base):
            continue
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = sorted(d for d in dirnames if d not in EXCLUDED_DIRS)
            for name in sorted(filenames):
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, PROJECT).replace(os.sep, "/")
                digest.update(rel.encode("utf-8"))
                digest.update(b"\0")
                with open(path, "rb") as handle:
                    digest.update(handle.read())
    return digest.hexdigest()[:8]


stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d%H%M")
build_id = "%s-%s" % (stamp, source_digest())

env.Append(  # noqa: F821
    CPPDEFINES=[
        ("HYDRO_BUILD_ID", env.StringifyMacro(build_id)),  # noqa: F821
        ("HYDRO_BUILD_ENV", env.StringifyMacro(env["PIOENV"])),  # noqa: F821
    ]
)
print("hydro-node build id: %s (%s)" % (build_id, env["PIOENV"]))  # noqa: F821
