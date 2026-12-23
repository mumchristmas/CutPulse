"""Build a local read-only viewer using the firmware's own WMJ1 decoder and plot."""
from pathlib import Path
import sys


def generate():
    directory = Path(__file__).resolve().parents[1] / "components" / "app_records"
    html = (directory / "index.html").read_text(encoding="utf-8")
    js = (directory / "view.js").read_text(encoding="utf-8")
    css = (directory / "view.css").read_text(encoding="utf-8")

    def between(text, left, right):
        return text[text.index(left):text.index(right, text.index(left))]

    # Keep the same parser and renderer but omit all network and device actions.
    common = js[:js.index("let startCode=")]
    parts = [
        common,
        between(js, "function button(", "function showList("),
        between(js, "function save(", '$("raw").onclick'),
        between(js, '$("csv").onclick', "// Idle tabs"),
        between(js, "function chooseTool(", "if (startCode)"),
        """
const input=$("input");
input.onchange=async()=>{
  const file=input.files[0];
  if(!file)return;
  input.disabled=true;
  $("record").hidden=true;
  $("blank").hidden=false;
  visible=new Uint32Array();choice=-1;data=raw=null;
  tell("");set("blank","正在校验记录…");
  try {
    const buf=await file.arrayBuffer();
    if(buf.byteLength<stride) throw Error("文件过短，无法读取 WMJ1 记录。");
    const id=new DataView(buf).getUint32(4,true);
    data=parse(buf,id);
    if(!data.count) throw Error("没有可预览的刀尖点。");
    current={id};
    set("file",file.name+" / "+size(file.size));
    set("title",new TextDecoder().decode(new Uint8Array(buf,16,64)).split("\\0")[0]||file.name);
    set("integrity",fmt(data.frames)+" 帧 · "+fmt(data.checked)+" 条记录通过 CRC 校验 · 坐标单位 mm");
    const messages=[];
    if(!data.end||data.partial) messages.push("记录不完整，已显示连续通过校验的部分。");
    if(new Set(data.parts.map(p=>p.ref)).size>1) messages.push("含多个坐标系，建议分工序查看。");
    tell(messages.join(" "));
    $("record").hidden=$("viewer").hidden=false;$("blank").hidden=true;
    chooseTool(-1);
  }catch(e){tell(e.message);set("blank","请重新选择 WMJ 文件。");}
  finally{input.disabled=false;input.value="";}
};
""",
    ]
    html = html[:html.index("<link rel=\"stylesheet")] + (
        '<meta http-equiv="Content-Security-Policy" content="default-src \x27none\x27; '
        'script-src \x27unsafe-inline\x27; style-src \x27unsafe-inline\x27; img-src data:; '
        'connect-src \x27none\x27; form-action \x27none\x27">'
        '<style>' + css +
        '#app{display:block;max-width:1400px}#input{width:min(calc(100% - 32px),400px);margin:0 16px 12px}'
        '#intro{padding:20px 16px 12px}</style></head><body>'
        '<header><div class="brand"><i class="signal"></i>CutPulse</div>'
        '<span id="state">WMJ 离线查看器</span></header>'
        '<div id="app"><p id="intro">选择已下载的 WMJ 原始文件。数据只在本机浏览器处理。</p>'
        '<input id="input" type="file" accept=".wmj" aria-label="打开记录">'
    ) + between(html, "<main>", '<dialog id="confirm">')
    html = html.replace("正在读取板载目录…", "等待选择加工记录")
    html = html.replace(between(html, '<button class="accent" id="raw"', '<button id="csv"'), "")
    html = html.replace(between(html, '<button id="del"', '</button>') + '</button>', "")
    assert "fetch(" not in "".join(parts)
    return html + "<script>" + "\n".join(parts) + "</script></body></html>"


if __name__ == "__main__":
    Path(sys.argv[1]).write_text(generate(), encoding="utf-8")

