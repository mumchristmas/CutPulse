"""Build docs/demo.html with the offline viewer and one synthetic WMJ1 job.

Run python3 tools/demo.py first to regenerate the board's public demo data.
"""

import base64
import gzip
import struct
import sys
import zlib
from pathlib import Path

import demo
import offline_view


def archive():
    """Wrap the board's exact point and spectrum bytes using history.c's layout."""
    source = (demo.out / "demo.bin").read_bytes()
    (count,) = struct.unpack_from("<I", source)
    if not count or len(source) != 4 + count * 116:
        raise ValueError("Invalid demo.bin")
    bands = 4 + count * 20
    name = "轴承座板 · 合成示例".encode()
    records = bytearray()

    def put(tag, payload):
        body = struct.pack("<I", 0x314A4D57 + tag) + payload
        if len(body) > 188:
            raise ValueError("Oversize WMJ1 record")
        body = body.ljust(188, b"\0")
        records.extend(body)
        records.extend(struct.pack("<I", zlib.crc32(body)))

    # One synthetic run with T1 at 12,000 rpm, 10 Hz, coincident MCS/WCS.
    put(0, struct.pack("<III64s", 1, 0, 1, name))
    index = []
    i = 0
    for title, points in demo.bearing_operations():
        start = i
        first = len(records) // 192 + 1
        op = struct.pack("<4I64sI64s", 1, 1, 99 + start, 100 + start, title.encode(), 1, name)
        put(1, struct.pack("<III", first, 0, 0) + op)
        for x, y, z, feed, load in points:
            dot = source[4 + i * 20 : 4 + (i + 1) * 20]
            spectrum = source[bands + i * 96 : bands + (i + 1) * 96]
            expected = struct.pack(
                "<3iHh",
                round(x * 1000),
                round(y * 1000),
                round(z * 1000),
                round(feed),
                round(load * 10),
            )
            if i >= count or dot[:16] != expected:
                raise ValueError("demo.bin differs from demo.py; regenerate it first")
            fields = struct.pack(
                "<3I12s38xHHBB",
                i * 100,
                100 + i,
                12000,
                dot[:12],
                1,
                0,
                1,
                5 if i == count - 1 else 1,
            )
            put(2, dot + spectrum + fields)
            i += 1
        index.append(struct.pack("<III", first, len(records) // 192, i - start) + op)
    if i != count:
        raise ValueError("Unexpected point count in demo.bin")
    for section in index:
        put(3, section)
    put(4, struct.pack("<6I", len(index), count, count, 0, (count - 1) * 100, 0))
    return bytes(records)


def generate():
    html = offline_view.generate()
    # Reuse the complete offline file reader, including CRC checks and CSV export.
    start = html.index('<p id="intro">')
    html = html[:start] + html[html.index('<input id="input"', start) :]
    html = html.replace('<input id="input"', '<input hidden id="input"')
    html = html.replace(
        "</header>",
        """
<button id="restore" hidden>返回示例</button>
<button id="open" disabled>打开 WMJ</button></header>""",
    )
    html = html.replace(
        '<button id="csv">',
        """
<button id="sample" class="accent" hidden>保存示例 WMJ</button>
<button id="csv">""",
    )
    html = html.replace(
        "</style>",
        """
header{flex-wrap:wrap;height:auto;min-height:60px;padding-block:10px}
@media(max-width:610px){#state{display:none}.brand{margin-right:auto}header button{padding:6px 8px}}
</style>""",
    )
    html = html.replace("WMJ 离线查看器", "WMJ 离线查看器 · 文件仅在本机处理")
    reader = "input.onchange=async()=>{\n  const file=input.files[0];"
    if reader not in html:
        raise ValueError("Offline file reader has changed")
    html = html.replace(reader, "async function openRecord(file){")
    packed = base64.b64encode(gzip.compress(archive(), compresslevel=9, mtime=0)).decode("ascii")
    script = """
let example;
async function display(file) {
  if (!file) return;
  $("open").disabled=$("restore").disabled=true;
  $("restore").hidden=!example || file===example;
  $("sample").hidden=file!==example;
  await openRecord(file);
  if (file===example && data && data.count) {
    // Initial camera for this 100 × 64 mm plate. The viewer selects peak S.
    angle=-.232;elevation=.626;fit=[112,52];redraw();
  }
  $("open").disabled=$("restore").disabled=false;
}
$("open").onclick=()=>input.click();
input.onchange=()=>display(input.files[0]);
$("sample").onclick=()=>save(example,example.name);
$("restore").onclick=()=>display(example);
(async()=>{
  try {
    const bytes=Uint8Array.from(atob("DATA_GZIP"),c=>c.charCodeAt(0));
    const decoded=new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"));
    example=new File([await new Response(decoded).arrayBuffer()],"bearing-plate.wmj");
    await display(example);
  } catch {
    $("open").disabled=false;
    set("blank","示例加载失败。请使用支持 gzip 解压的新版浏览器，或打开本机 WMJ 文件。");
  }
})();
"""
    return html.replace("</script>", script.replace("DATA_GZIP", packed) + "</script>")


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    output = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "docs" / "demo.html"
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(generate(), encoding="utf-8")
