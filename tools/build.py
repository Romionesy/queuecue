"""把 web/index.html 打包成網站（docs/）和 ESP32 用的 webpage.h

做三件事：
1. 字型只留下頁面用到的字（台灣珍珠體原檔 7MB，縮完只剩幾十 KB）
2. 把圖示和字型塞進 HTML，和時刻表圖片一起輸出到 docs/（GitHub Pages 的網站就是這個資料夾）
3. 頁面壓縮後和時刻表圖片一起轉成 C 陣列，輸出到 esp32/queuecue_esp32/webpage.h

換時刻表：把新圖片壓好放到 web/assets/timetable-up.webp、timetable-down.webp 再重跑

只有改了 web/ 裡的東西之後才需要重跑：
    pip install fonttools brotli
    python tools/build.py
"""

import base64
import gzip
import io
import re
import shutil
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
WEB = ROOT / "web"
SRC_HTML = WEB / "index.html"
FONT_SRC = ROOT / "tools" / "fonts" / "TaiwanPearl-Regular.woff2"
FONT_OUT = WEB / "assets" / "TaiwanPearl-subset.woff2"
SITE = ROOT / "docs"
HEADER_OUT = ROOT / "esp32" / "queuecue_esp32" / "webpage.h"


def subset_font(text: str) -> bytes:
    chars = set(text) | {chr(c) for c in range(0x20, 0x7F)}
    chars = {c for c in chars if not c.isspace() or c == " "}
    font = TTFont(FONT_SRC)
    opts = subset.Options()
    opts.flavor = "woff2"
    opts.layout_features = ["*"]
    sub = subset.Subsetter(opts)
    sub.populate(text="".join(sorted(chars)))
    sub.subset(font)
    buf = io.BytesIO()
    font.flavor = "woff2"
    font.save(buf)
    return buf.getvalue()


MIME = {".svg": "image/svg+xml", ".woff2": "font/woff2"}
# 時刻表圖片比較大，另外當成檔案提供，打開時刻表時才載入
SEPARATE_FILES = ["timetable-up.webp", "timetable-down.webp"]


def data_uri(path: Path) -> str:
    return f"data:{MIME[path.suffix]};base64," + base64.b64encode(path.read_bytes()).decode()


def c_array(name: str, data: bytes) -> str:
    rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 20]) for i in range(0, len(data), 20)]
    return (f"const size_t {name}_LEN = {len(data)};\n"
            f"const uint8_t {name}[] PROGMEM = {{\n  " + ",\n  ".join(rows) + "\n};\n\n")


def main():
    html = SRC_HTML.read_text(encoding="utf-8")

    font = subset_font(html)
    FONT_OUT.write_bytes(font)

    page = re.sub(r"assets/[\w.-]+\.(?:svg|woff2)", lambda m: data_uri(WEB / m.group(0)), html)

    # 網站：index.html + 時刻表圖片
    (SITE / "assets").mkdir(parents=True, exist_ok=True)
    (SITE / "index.html").write_text(page, encoding="utf-8")
    (SITE / ".nojekyll").touch()
    for f in SEPARATE_FILES:
        shutil.copyfile(WEB / "assets" / f, SITE / "assets" / f)

    # ESP32：同一份頁面壓縮後放進程式
    gz = gzip.compress(page.encode("utf-8"), compresslevel=9, mtime=0)
    out = ("// 這個檔案由 tools/build.py 自動產生，不要手動修改\n"
           "// 內容是 web/index.html（已壓縮）和時刻表圖片\n"
           "#pragma once\n"
           "#include <Arduino.h>\n\n")
    out += c_array("WEBPAGE_GZ", gz)
    for f in SEPARATE_FILES:
        out += c_array(re.sub(r"\W", "_", f).upper(), (WEB / "assets" / f).read_bytes())
    HEADER_OUT.write_text(out, encoding="utf-8")

    images = sum((WEB / "assets" / f).stat().st_size for f in SEPARATE_FILES)
    print(f"字型子集  {len(font) / 1024:.1f} KB")
    print(f"網站      {len(page.encode()) / 1024:.1f} KB + 時刻表 {images / 1024:.1f} KB -> {SITE.relative_to(ROOT)}/")
    print(f"ESP32     頁面 {len(gz) / 1024:.1f} KB + 時刻表 -> {HEADER_OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
