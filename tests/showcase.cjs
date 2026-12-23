// Exercise the exact HTML that a reader downloads from the repository.
const { chromium } = require("playwright");
const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { resolve } = require("node:path");
const { pathToFileURL } = require("node:url");

const file = (path) => resolve(__dirname, "..", path);
const source = readFileSync(file("components/app_dashboard/demo.bin"));
const count = source.readUInt32LE(0);

function compareSamples(wmj) {
    const spectra = 4 + count * 20;
    let i = 0;
    for (let p = 0; p < wmj.length; p += 192) {
        if (wmj.readUInt32LE(p) !== 0x314a4d59) continue;
        const dot = 4 + 20 * i,
            bands = spectra + 96 * i;
        assert.deepEqual(wmj.subarray(p + 4, p + 24), source.subarray(dot, dot + 20));
        assert.deepEqual(wmj.subarray(p + 24, p + 120), source.subarray(bands, bands + 96));
        i++;
    }
    assert.equal(i, count);
}

(async () => {
    const browser = await chromium.launch({ headless: true, executablePath: process.env.CHROMIUM });
    try {
        const page = await browser.newPage({ offline: true, locale: "zh-CN" });
        page.setDefaultTimeout(6000);
        const errors = [];
        page.on("pageerror", (e) => errors.push(e.message));
        page.on("request", (r) => {
            if (!r.url().startsWith("file:")) errors.push(r.url());
        });
        await page.goto(pathToFileURL(file("docs/demo.html")).href);
        await page.locator("#plot").waitFor();
        assert.equal(await page.textContent("#npoints"), "13,954 / 13,954");
        assert.equal(await page.textContent("#sounds"), "13,954 点");
        assert.match(await page.textContent("#integrity"), /13,966 条记录通过 CRC 校验/);
        assert.match(await page.textContent("#values"), /S 42\.8 %.*主峰 5400 Hz/);
        async function download(id) {
            const [d] = await Promise.all([page.waitForEvent("download"), page.click(id)]);
            return readFileSync(await d.path());
        }
        const sample = await download("#sample");
        compareSamples(sample);
        const sizes = [3478, 3348, 1584, 1984, 3560];
        assert.equal(await page.locator("#ops option").count(), sizes.length + 1);
        for (const [i, size] of sizes.entries()) {
            await page.selectOption("#ops", String(i));
            const csv = (await download("#csv")).toString().trim().split(/\r?\n/);
            assert.equal(csv.length, size + 1);
            assert.ok(csv.slice(1).every((line) => line.endsWith(",1," + (i + 1))));
        }
        const local = { name: "test.wmj", mimeType: "application/octet-stream" };
        await page.setInputFiles("#input", { ...local, buffer: Buffer.alloc(2048) });
        await page.locator("#notice").waitFor();
        assert.match(await page.textContent("#notice"), /文件头校验失败/);
        await page.setInputFiles("#input", { ...local, buffer: sample });
        await page.locator("#plot").waitFor();
        assert.equal(await page.isVisible("#sample"), false);
        await page.click("#restore");
        await page.locator("#sample").waitFor();
        assert.deepEqual(errors, []);
        console.log(
            "PASS offline demo, board data, five CSV exports, corrupt file, reopen and restore",
        );
    } finally {
        await browser.close();
    }
})().catch((e) => {
    console.error(e);
    process.exitCode = 1;
});
