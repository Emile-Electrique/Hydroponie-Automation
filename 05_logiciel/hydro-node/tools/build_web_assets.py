"""PlatformIO pre-build script: embeds the offline web UI into the firmware.

Every file under web/ is gzip-compressed (level 9, mtime 0, no file name, so
the output is reproducible) and emitted as a byte array in
src/generated/web_assets.h together with its content type and a strong ETag
(first 16 hex digits of the SHA-256 of the uncompressed bytes).

Nothing is fetched from a network at build time or at run time: uPlot is
vendored under web/vendor/ with its MIT license. The header is rewritten only
when its content changes, so unchanged UI files do not force a rebuild.

TWO downloads per page load. index.html's local stylesheets are inlined into
it (the page's CSP allows inline styles), and its local scripts, in their
order, become one file, /app.bundle.js (the CSP keeps script-src 'self': an
inline script would be blocked, as it was on the board). Neither is embedded
separately. On the node each parallel download holds its own lwIP and Wi-Fi
buffers: eight files, six at a time, took the free heap from 62 KB to 17 KB on
one cold page load (hardware, 2026-11-19), and from a phone on the access point
to 11 KB. The web/ sources stay separate files, served as they are by the mock.
"""

import gzip
import hashlib
import io
import os
import re
import sys

Import("env")  # noqa: F821  (provided by SCons)

PROJECT = env.subst("$PROJECT_DIR")  # noqa: F821
WEB_DIR = os.path.join(PROJECT, "web")
OUT_DIR = os.path.join(PROJECT, "src", "generated")
OUT_FILE = os.path.join(OUT_DIR, "web_assets.h")

CONTENT_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".js": "application/javascript; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".svg": "image/svg+xml",
    ".json": "application/json; charset=utf-8",
    ".txt": "text/plain; charset=utf-8",
    ".ico": "image/x-icon",
    ".png": "image/png",
}

REQUIRED = ("index.html",)


def gzip_bytes(data):
    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, compresslevel=9, mtime=0) as gz:
        gz.write(data)
    return buf.getvalue()


LINK_RE = re.compile(r'<link rel="stylesheet" href="(/[^"]+\.css)">\s*\n?')
SCRIPT_RE = re.compile(r'<script src="(/[^"]+\.js)"></script>\s*\n?')


BUNDLE = "app.bundle.js"


def inline_into_index(files):
    """Inline index.html's stylesheets and bundle its scripts; return the files used."""
    html = files["index.html"].decode("utf-8")
    used = set()

    def gather(regex, kind):
        parts = []
        for match in regex.finditer(html):
            rel = match.group(1).lstrip("/")
            if rel not in files:
                sys.stderr.write("build_web_assets: index.html refers to missing /%s\n" % rel)
                env.Exit(1)  # noqa: F821
            text = files[rel].decode("utf-8")
            closing = "</" + kind
            if closing in text.lower():
                sys.stderr.write("build_web_assets: /%s contains %s and cannot be inlined\n" % (rel, closing))
                env.Exit(1)  # noqa: F821
            parts.append("/* %s */\n%s" % (match.group(1), text))
            used.add(rel)
        return parts

    styles = gather(LINK_RE, "style")
    scripts = gather(SCRIPT_RE, "script")

    def replace_all(source, regex, block):
        first = regex.search(source)
        if first is None:
            return source
        head, tail = source[:first.start()], source[first.start():]
        return head + block + regex.sub("", tail)

    if styles:
        html = replace_all(html, LINK_RE, "<style>\n" + "\n".join(styles) + "\n</style>\n")
    if scripts:
        # Separate statements: a file that ends without a semicolon must not
        # run into the next one.
        files[BUNDLE] = ("\n;\n".join(scripts) + "\n").encode("utf-8")
        html = replace_all(html, SCRIPT_RE, '<script src="/%s"></script>\n' % BUNDLE)
    files["index.html"] = html.encode("utf-8")
    return used


def collect():
    files = {}
    for dirpath, dirnames, filenames in os.walk(WEB_DIR):
        dirnames.sort()
        for name in sorted(filenames):
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, WEB_DIR).replace(os.sep, "/")
            ext = os.path.splitext(name)[1].lower()
            if ext not in CONTENT_TYPES:
                sys.stderr.write("build_web_assets: skipping %s (unknown type)\n" % rel)
                continue
            with open(path, "rb") as handle:
                files[rel] = handle.read()
    used = inline_into_index(files) if "index.html" in files else set()
    assets = []
    for rel in sorted(files):
        if rel in used:
            continue  # inlined into index.html, never requested on its own
        raw = files[rel]
        assets.append(
            {
                "path": "/" + rel,
                "type": CONTENT_TYPES[os.path.splitext(rel)[1].lower()],
                "raw_len": len(raw),
                "gz": gzip_bytes(raw),
                "etag": hashlib.sha256(raw).hexdigest()[:16],
            }
        )
    print("build_web_assets: folded into index.html (styles) and /%s (scripts): %s"
          % (BUNDLE, ", ".join("/" + r for r in sorted(used))))
    return assets


def render(assets):
    lines = [
        "// web_assets.h -- GENERATED by tools/build_web_assets.py from web/. Do not edit.",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace web_assets {",
        "",
        "struct Asset {",
        "  const char *path;",
        "  const char *content_type;",
        "  const uint8_t *gz;",
        "  size_t gz_len;",
        "  size_t raw_len;",
        "  const char *etag;",
        "};",
        "",
    ]
    total = 0
    for index, asset in enumerate(assets):
        data = asset["gz"]
        total += len(data)
        lines.append("// %s (%d bytes, %d gzip)" % (asset["path"], asset["raw_len"], len(data)))
        lines.append("static const uint8_t kData%d[] = {" % index)
        for start in range(0, len(data), 20):
            chunk = data[start:start + 20]
            lines.append("  " + ",".join("0x%02x" % b for b in chunk) + ",")
        lines.append("};")
        lines.append("")
    lines.append("static const Asset kAssets[] = {")
    for index, asset in enumerate(assets):
        lines.append(
            '  {"%s", "%s", kData%d, sizeof(kData%d), %d, "\\"%s\\""},'
            % (asset["path"], asset["type"], index, index, asset["raw_len"], asset["etag"])
        )
    lines.append("};")
    lines.append("static const size_t kAssetCount = %d;" % len(assets))
    lines.append("static const size_t kAssetsGzipBytes = %d;" % total)
    lines.append("")
    lines.append("}  // namespace web_assets")
    lines.append("")
    return "\n".join(lines), total


def main():
    if not os.path.isdir(WEB_DIR):
        sys.stderr.write("build_web_assets: web/ directory missing\n")
        env.Exit(1)  # noqa: F821
    assets = collect()
    names = {a["path"].lstrip("/") for a in assets}
    for required in REQUIRED:
        if required not in names:
            sys.stderr.write("build_web_assets: web/%s is required\n" % required)
            env.Exit(1)  # noqa: F821
    text, total = render(assets)
    os.makedirs(OUT_DIR, exist_ok=True)
    previous = None
    if os.path.exists(OUT_FILE):
        with open(OUT_FILE, "r", encoding="utf-8") as handle:
            previous = handle.read()
    if previous != text:
        with open(OUT_FILE, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
    print("build_web_assets: %d files, %d bytes gzip" % (len(assets), total))


main()
