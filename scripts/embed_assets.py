#!/usr/bin/env python3
import gzip
import os
import sys
import re

def to_c_array(name: str, data: bytes) -> str:
    gz = gzip.compress(data, compresslevel=9)
    lines = [f"static const unsigned char {name}[] = {{"]
    for i in range(0, len(gz), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in gz[i:i+16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append(f"static const unsigned int {name}_LEN = {len(gz)}u;")
    return "\n".join(lines)

def sanitize_name(name: str) -> str:
    """Convert filename to valid C symbol name."""
    # Remove extension, replace non-alphanumeric with underscore
    base = os.path.splitext(name)[0]
    return re.sub(r'[^a-zA-Z0-9]', '_', base).upper()

def get_mime_type(path: str) -> str:
    ext = os.path.splitext(path)[1].lower()
    if ext == '.js':
        return 'application/javascript; charset=utf-8'
    elif ext == '.css':
        return 'text/css; charset=utf-8'
    elif ext == '.html':
        return 'text/html; charset=utf-8'
    elif ext == '.json':
        return 'application/json; charset=utf-8'
    elif ext == '.wasm':
        return 'application/wasm'
    elif ext in ('.png', '.jpg', '.jpeg', '.gif', '.webp', '.svg'):
        return f'image/{ext[1:]}'
    elif ext in ('.woff', '.woff2', '.ttf', '.eot'):
        return f'font/{ext[1:]}'
    return 'application/octet-stream'

def main():
    dist_dir = sys.argv[1]
    out_file = sys.argv[2]

    # Always embed index.html, app.js, app.css with fixed names
    fixed_files = [
        ("ASSET_INDEX_HTML_GZ", os.path.join(dist_dir, "index.html")),
        ("ASSET_APP_JS_GZ", os.path.join(dist_dir, "assets", "app.js")),
        ("ASSET_APP_CSS_GZ", os.path.join(dist_dir, "assets", "app.css")),
    ]

    # Scan dist/assets for all other files (chunks, etc.)
    assets_dir = os.path.join(dist_dir, "assets")
    dynamic_files = []
    if os.path.isdir(assets_dir):
        for fname in sorted(os.listdir(assets_dir)):
            fpath = os.path.join(assets_dir, fname)
            if os.path.isfile(fpath) and fname not in ("app.js", "app.css"):
                sym = f"ASSET_{sanitize_name(fname)}_GZ"
                dynamic_files.append((sym, fpath, fname))

    parts = [
        "#ifndef ORBIS_ASSETS_H",
        "#define ORBIS_ASSETS_H",
        "",
    ]

    # Fixed assets
    for sym, path in fixed_files:
        if os.path.exists(path):
            with open(path, "rb") as f:
                parts.append(to_c_array(sym, f.read()))
                parts.append("")
        else:
            parts.append(f"static const unsigned char {sym}[] = {{ 0x00 }};")
            parts.append(f"static const unsigned int {sym}_LEN = 0u;")
            parts.append("")

    # Dynamic assets
    for sym, path, orig_name in dynamic_files:
        with open(path, "rb") as f:
            parts.append(to_c_array(sym, f.read()))
            parts.append("")

    # Asset registry for http_server.c to iterate
    parts.append("/* Asset registry for dynamic serving */")
    parts.append("typedef struct {")
    parts.append("    const char *path;")
    parts.append("    const unsigned char *data;")
    parts.append("    unsigned int len;")
    parts.append("    const char *mime;")
    parts.append("} asset_entry_t;")
    parts.append("")
    parts.append("static const asset_entry_t g_asset_registry[] = {")
    # Fixed entries
    parts.append('    { "/", ASSET_INDEX_HTML_GZ, ASSET_INDEX_HTML_GZ_LEN, "text/html; charset=utf-8" },')
    parts.append('    { "/assets/app.js", ASSET_APP_JS_GZ, ASSET_APP_JS_GZ_LEN, "application/javascript; charset=utf-8" },')
    parts.append('    { "/assets/app.css", ASSET_APP_CSS_GZ, ASSET_APP_CSS_GZ_LEN, "text/css; charset=utf-8" },')
    # Dynamic entries
    for sym, path, orig_name in dynamic_files:
        mime = get_mime_type(orig_name)
        parts.append(f'    {{ "/assets/{orig_name}", {sym}, {sym}_LEN, "{mime}" }},')
    parts.append("    { 0, 0, 0, 0 }")
    parts.append("};")
    parts.append("")
    parts.append("#endif")
    with open(out_file, "w", encoding="utf-8") as out:
        out.write("\n".join(parts) + "\n")
    print(f"Generated {out_file} with {len(fixed_files) + len(dynamic_files)} assets")

if __name__ == "__main__":
    main()
