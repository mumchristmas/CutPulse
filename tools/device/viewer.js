import * as T from "three";
import { GLTFLoader } from "three/addons/loaders/GLTFLoader.js";
import { OrbitControls } from "three/addons/controls/OrbitControls.js";

const $ = (id) => document.getElementById(id);
const data = JSON.parse($("data").textContent);
$("data").remove();
const pages = [
    [
        "map",
        "3D 刀路",
        "3D 刀路",
        "沿刀尖轨迹查看主轴负载，暖色标出负载较高的区段。",
        "M12 2 2.8 7v10l9.2 5 9.2-5V7L12 2Zm0 20V12m9.2-5L12 12 2.8 7M7.5 4.5l9.2 5",
    ],
    [
        "load",
        "负载",
        "负载与进给",
        "对照近 30 秒的进给曲线和负载变化。加宽的 S 行显示主轴负载。",
        "M3 19h18M3 19V5M6 14l4-6 4 4 6-8",
    ],
    [
        "sound",
        "声音",
        "声音瀑布图",
        "板载麦克风采集加工声。横向看时间，纵向看频率，颜色表示强度。",
        "M2 10v4m4-8v12m4-15v18m4-14v10m4-12v14m4-9v4",
    ],
    [
        "spectrum",
        "声谱",
        "刀尖声谱",
        "按主峰频率为刀路着色，下方频谱对应选中点的加工声音。",
        "M3 20h18M3 16l3-6 3 4 4-11 3 13 3-9 2 4",
    ],
    [
        "records",
        "记录",
        "加工记录",
        "从开始采集到结束保存，记录可跨多次装夹，按刀具和工序回看。",
        "M3 5h18v4H3zM5 9v11h14V9m-9 4h4",
    ],
    [
        "connect",
        "连接",
        "机床连接",
        "在局域网中自动发现机床，也可以手动填写地址、调整采样率。",
        "M2 8a15 15 0 0 1 20 0M5 12a10.5 10.5 0 0 1 14 0m-11 4a6 6 0 0 1 8 0m-4 3h.01",
    ],
];
const canvas = $("model"),
    stage = $("stage"),
    originalGuide = $("guide").innerHTML;
const tabs = [],
    textures = {};
let current = "",
    lcd = null,
    render = () => {};
function select(id) {
    const index = pages.findIndex((entry) => entry[0] === id);
    current = id;
    const [, short, title, description] = pages[index];
    $("heading").textContent = title;
    $("description").textContent = description;
    $("number").textContent = ("0" + (index + 1)).slice(-2);
    $("progress").style.width = ((index + 1) / pages.length) * 100 + "%";
    tabs.forEach((b, j) => b.setAttribute("aria-pressed", String(j === index)));
    $("fallback").src = data.screens[id];
    $("fallback").alt = short + "画面";
    if (lcd) {
        lcd.map = textures[id];
        lcd.needsUpdate = true;
        render();
    }
}
for (const [id, label, , , icon] of pages) {
    const b = document.createElement("button");
    b.type = "button";
    b.dataset.screen = id;
    b.innerHTML =
        '<svg aria-hidden="true" viewBox="0 0 24 24"><path d="' + icon + '"/></svg>' + label;
    b.addEventListener("click", () => select(id));
    tabs.push(b);
    $("screens").appendChild(b);
}
select("map");
$("screens").addEventListener("keydown", (e) => {
    if (e.key !== "ArrowLeft" && e.key !== "ArrowRight") return;
    const offset = e.key === "ArrowRight" ? 1 : tabs.length - 1;
    const next = tabs[(tabs.indexOf(document.activeElement) + offset) % tabs.length];
    next.focus();
    next.click();
    e.preventDefault();
});
function fallback() {
    document.body.classList.add("static");
    $("wait").hidden = true;
    $("guide").textContent = "当前浏览器无法显示三维模型，已切换为屏幕截图。";
}
async function init() {
    const renderer = new T.WebGLRenderer({
        canvas,
        antialias: true,
        alpha: true,
        powerPreference: "low-power",
    });
    const scene = new T.Scene();
    const camera = new T.PerspectiveCamera(25, 1, 1, 550);
    const controls = new OrbitControls(camera, canvas);
    controls.enablePan = false;
    controls.enableDamping = false;
    controls.rotateSpeed = 0.7;
    controls.zoomSpeed = 0.8;
    controls.zoomToCursor = false;
    const modelBytes = Uint8Array.from(atob(data.model), (c) => c.charCodeAt(0));
    delete data.model;
    const images = new T.TextureLoader();
    const gltf = new GLTFLoader().parseAsync(modelBytes.buffer, "");
    await Promise.all(
        pages.map(async ([id]) => {
            const tex = await images.loadAsync(data.screens[id]);
            tex.flipY = false;
            tex.colorSpace = T.SRGBColorSpace;
            tex.anisotropy = Math.min(8, renderer.capabilities.getMaxAnisotropy());
            textures[id] = tex;
        }),
    );
    const model = (await gltf).scene;
    const bounds = new T.Box3().setFromObject(model);
    const ratio = 44.9 / bounds.getSize(new T.Vector3()).x;
    model.scale.multiplyScalar(ratio);
    model.position.sub(bounds.getCenter(new T.Vector3()).multiplyScalar(ratio));
    lcd = new T.MeshBasicMaterial({ map: textures[current], toneMapped: false });
    let found = false;
    model.traverse((obj) => {
        if (!obj.isMesh) return;
        if (/AMOLED/i.test(obj.material.name)) {
            obj.material = lcd;
            found = true;
            return;
        }
        if (obj.material.map) {
            obj.material.map.anisotropy = 8;
            obj.material.roughness = 0.65;
        }
        if (obj.material.name === "Black bezel") {
            obj.material.roughness = 0.31;
            obj.material.clearcoat = 0.09;
        }
        if (obj.material.name === "Porcelain white PC") {
            obj.material.roughness = 0.48;
            obj.material.clearcoat = 0;
            obj.material.specularIntensity = 0.42;
        }
    });
    if (!found) throw new Error("Missing display material");
    scene.add(model, new T.HemisphereLight(0xe6f4ff, 0xc7d4e5, 1.28));
    function light(x, y, z, color, power) {
        const lamp = new T.DirectionalLight(color, power);
        lamp.position.set(x, y, z);
        scene.add(lamp);
    }
    light(-0.72, 0.86, 1, 0xfff8ed, 2.03);
    light(0.9, 0.33, -0.51, 0xd8edff, 1.05);
    light(0.17, -0.7, -1, 0xe5ebff, 1.1);
    light(0.29, 0.97, -0.31, 0xfffefa, 0.51);
    let frame = 0;
    render = () => {
        if (!frame)
            frame = requestAnimationFrame(() => {
                frame = 0;
                renderer.render(scene, camera);
            });
    };
    const initial = new T.Vector3(0.585, 0.48, 1).normalize(),
        face = new T.Vector3(0, 0, 1);
    let baseDistance = 150,
        anim = 0;
    function stop() {
        cancelAnimationFrame(anim);
        anim = 0;
    }
    function updateView(target, factor = 1, immediate = false) {
        stop();
        const origin = camera.position.clone(),
            from = origin.clone().normalize();
        const axis = new T.Vector3().crossVectors(from, target).normalize();
        if (!axis.lengthSq()) axis.set(0, 1, 0);
        const angle = from.angleTo(target),
            start = performance.now(),
            distance = baseDistance * factor;
        const duration =
            immediate || matchMedia("(prefers-reduced-motion:reduce)").matches ? 0 : 420;
        function animate(t) {
            let k = duration ? Math.min(1, Math.max(0, (t - start) / duration)) : 1;
            k = k * k * (3 - 2 * k);
            camera.position
                .copy(from)
                .applyAxisAngle(axis, angle * k)
                .multiplyScalar(T.MathUtils.lerp(origin.length(), distance, k));
            controls.update();
            render();
            if (k < 1) anim = requestAnimationFrame(animate);
        }
        animate(start);
    }
    controls.addEventListener("start", stop);
    controls.addEventListener("change", render);
    $("front").onclick = () => updateView(face, 0.87);
    $("reset").onclick = () => updateView(initial);
    function size() {
        const w = stage.clientWidth,
            h = stage.clientHeight;
        if (!w || !h) return;
        stop();
        camera.aspect = w / h;
        camera.updateProjectionMatrix();
        const dist =
            Math.max(67, 57 / camera.aspect) / (2 * Math.tan((camera.fov * Math.PI) / 360));
        camera.position.multiplyScalar(dist / baseDistance);
        baseDistance = dist;
        controls.minDistance = dist * 0.49;
        controls.maxDistance = dist * 1.75;
        camera.far = Math.max(550, dist * 2.5);
        camera.updateProjectionMatrix();
        renderer.setPixelRatio(Math.min(2.5, Math.max(1.25, devicePixelRatio)));
        renderer.setSize(w, h, false);
        controls.update();
        render();
    }
    camera.position.copy(initial).multiplyScalar(baseDistance);
    size();
    new ResizeObserver(size).observe(stage);
    canvas.addEventListener("keydown", (e) => {
        if (
            !["ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "+", "=", "-", "0"].includes(e.key)
        )
            return;
        e.preventDefault();
        stop();
        if (e.key === "0") return updateView(initial);
        const spherical = new T.Spherical().setFromVector3(camera.position);
        if (e.key === "ArrowUp") spherical.phi -= 0.18;
        if (e.key === "ArrowDown") spherical.phi += 0.18;
        if (e.key === "ArrowLeft") spherical.theta -= 0.22;
        if (e.key === "ArrowRight") spherical.theta += 0.22;
        if (e.key === "+" || e.key === "=") spherical.radius *= 0.9;
        if (e.key === "-") spherical.radius *= 1.11;
        spherical.makeSafe();
        camera.position.setFromSpherical(spherical);
        controls.update();
    });
    canvas.addEventListener("webglcontextlost", (e) => {
        e.preventDefault();
        fallback();
    });
    canvas.addEventListener("webglcontextrestored", () => {
        document.body.classList.remove("static");
        $("guide").innerHTML = originalGuide;
        render();
    });
    $("wait").hidden = true;
    render();
}
init().catch((error) => {
    console.error(error);
    fallback();
});
