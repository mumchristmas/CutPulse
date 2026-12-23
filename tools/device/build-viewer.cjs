/* Run after installing dependencies in this directory. */
const path = require("node:path");
const fs = require("node:fs");
const src = path.resolve(process.argv[2] || path.join(__dirname, "../.."));
const out = path.resolve(process.argv[3] || path.join(src, "docs/device.html"));
const nodeModules = path.resolve(process.env.WM_MODULES || path.join(__dirname, "node_modules"));
const { buildSync } = require(path.join(nodeModules, "esbuild"));
const {
    outputFiles: [js],
} = buildSync({
    entryPoints: [path.join(__dirname, "viewer.js")],
    format: "iife",
    bundle: true,
    legalComments: "inline",
    minify: true,
    write: false,
    nodePaths: [nodeModules],
    target: "es2020",
});
const b64 = (p) => fs.readFileSync(path.join(src, p)).toString("base64");
const data = { model: b64("evidence/showcase/Mosaico.glb"), screens: {} };
for (const id of ["map", "load", "sound", "spectrum", "records", "connect"]) {
    data.screens[id] = "data:image/png;base64," + b64("docs/" + id + ".png");
}
const license = fs.readFileSync(path.join(nodeModules, "three/LICENSE"), "utf8");
const html = fs
    .readFileSync(path.join(__dirname, "viewer.html"), "utf8")
    .replace("<!--THREE_LICENSE-->", () => "<!-- Three.js and its addons\n" + license + "-->")
    .replace(
        "<!--DATA-->",
        () => '<script type="application/json" id="data">' + JSON.stringify(data) + "</script>",
    )
    .replace(
        "<!--VIEWER-->",
        () => "<script>" + js.text.replace(/<\/script/gi, "<\\/script") + "</script>",
    );
fs.writeFileSync(out, html);
console.log(out, fs.statSync(out).size, "bytes");
