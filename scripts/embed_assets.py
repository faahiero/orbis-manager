#!/usr/bin/env python3
import gzip
import os
import sys

def to_c_array(name: str, data: bytes) -> str:
    gz = gzip.compress(data, compresslevel=9)
    lines = [f"static const unsigned char {name}[] = {{"]
    for i in range(0, len(gz), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in gz[i:i+16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append(f"static const unsigned int {name}_LEN = {len(gz)}u;")
    return "\n".join(lines)

def main():
    dist_dir = sys.argv[1]
    out_file = sys.argv[2]

    files = [
        ("ASSET_INDEX_HTML_GZ", os.path.join(dist_dir, "index.html")),
        ("ASSET_APP_JS_GZ", os.path.join(dist_dir, "assets", "app.js")),
        ("ASSET_APP_CSS_GZ", os.path.join(dist_dir, "assets", "app.css")),
    ]

    parts = [
        "#ifndef ORBIS_ASSETS_H",
        "#define ORBIS_ASSETS_H",
        "",
    ]

    for sym, path in files:
        if os.path.exists(path):
            with open(path, "rb") as f:
                parts.append(to_c_array(sym, f.read()))
                parts.append("")
        else:
            parts.append(f"static const unsigned char {sym}[] = {{ 0x00 }};")
            parts.append(f"static const unsigned int {sym}_LEN = 0u;")
            parts.append("")

    parts.append("#endif")
    with open(out_file, "w", encoding="utf-8") as out:
        out.write("\n".join(parts) + "\n")
    print(f"Generated {out_file}")

if __name__ == "__main__":
    main()
