#!/usr/bin/env node
// Optional browser integration check; assets remain local and are never required by CI.
import assert from "node:assert/strict";
import { createServer } from "node:http";
import { readFile, mkdir } from "node:fs/promises";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import path from "node:path";
const require = createRequire(import.meta.url);
const { chromium } = require(process.env.ECUSIM_PLAYWRIGHT_MODULE || "../build/viewer-tests/node_modules/playwright-core");
const root = fileURLToPath(new URL("../resources/vehicle-viewer/", import.meta.url));
const server = createServer(async (req, res) => {
    const pathname = new URL(req.url, "http://localhost").pathname;
    const filename = path.resolve(root, "." + (pathname === "/" ? "/index.html" : pathname));
    if (!filename.startsWith(path.resolve(root) + path.sep)) { res.writeHead(403).end(); return; }
    try {
        res.setHeader("Content-Type", ({ ".html": "text/html", ".js": "text/javascript", ".css": "text/css" })[path.extname(filename)] || "application/octet-stream");
        res.end(await readFile(filename));
    } catch { res.writeHead(404).end(); }
});
await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
let browser;
try {
    browser = await chromium.launch({ headless: true, executablePath: process.env.ECUSIM_CHROME_PATH ||
        (process.platform === "darwin" ? "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" : undefined) });
    const page = await browser.newPage({ viewport: { width: 1200, height: 800 } });
    const errors = [], requests = [];
    page.on("pageerror", e => errors.push(e.message));
    page.on("request", req => { if (/^https?:/.test(req.url()) && !req.url().startsWith("http://127.0.0.1:")) requests.push(req.url()); });
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    await page.waitForSelector('body[data-viewer-ready="true"]');
    let asset;
    await page.exposeFunction("readTestModelChunk", offset => asset.subarray(offset, offset + 1024 * 1024).toString("base64"));
    // Vehicle IDs are add-on identities; the simulation selects layout, markers and wiring.
    // ECUSIM_TEST_ASSETS may hold <simulation>.glb files (manual-car.glb, motorcycle.glb).
    const vehicles = [["test-manual-car", "manual-car"], ["test-motorcycle", "motorcycle"], ["sedan", "automatic-car"],
        ["test-motorcycle", "motorcycle"], ["sedan", "automatic-car"]];
    for (const [id, simulation] of vehicles) {
        const bike = simulation === "motorcycle";
        const state = { model: { id, name: id, simulation }, running: false,
            vehicle: { id, simulation, motorcycle: bike, manual: simulation !== "automatic-car", manualGear: 0 },
            ecus: [{ name: "ECM", state: "ok", diagIndex: 0 }, { name: "ABS", state: "ok", diagIndex: 2 }],
            targets: [{ id: "wss_fl", name: bike ? "Front wheel" : "Wheel FL", ecu: "ABS" },
                { id: "ect", name: "Coolant", ecu: "ECM" }, { id: "ecm", name: "ECM", ecu: "ECM" }, { id: "abs", name: "ABS", ecu: "ABS" },
                ...(bike ? [{ id: "side_stand", name: "Side stand", ecu: "ECM" }] : [])],
            sensors: [{ id: "wss_fl", value: 0, trueValue: 0 }, { id: "ect", value: 89, trueValue: 89 },
                ...(bike ? [{ id: "side_stand", value: 1, trueValue: 0, circuit: "Open circuit", faulted: true }] : [])],
            faults: bike ? [{ targetId: "side_stand", type: "Open circuit" }] : [] };
        await page.evaluate(s => window.vehicleViewer.setState(s), state);
        const render = await page.evaluate(() => window.vehicleViewer.getRenderState());
        assert.equal(render.vehicle, id); assert.equal(render.simulation, simulation);
        if (id !== "sedan" && process.env.ECUSIM_TEST_ASSETS) {
            asset = await readFile(path.join(process.env.ECUSIM_TEST_ASSETS, simulation + ".glb"));
            await page.evaluate(async size => {
                const bytes = new Uint8Array(size);
                for (let offset = 0; offset < size; offset += 1024 * 1024) {
                    const chunk = atob(await window.readTestModelChunk(offset));
                    for (let i = 0; i < chunk.length; i++) bytes[offset + i] = chunk.charCodeAt(i);
                }
                await window.vehicleViewer.loadModelForTest(bytes.buffer);
            }, asset.length);
            assert.equal((await page.evaluate(() => window.vehicleViewer.getRenderState())).modelLoaded, true);
        }
        await page.locator("#exterior").click();
        await page.waitForTimeout(250);
        if (process.env.ECUSIM_VIEWER_SCREENSHOT_DIR) {
            await mkdir(process.env.ECUSIM_VIEWER_SCREENSHOT_DIR, { recursive: true });
            await page.screenshot({ path: path.join(process.env.ECUSIM_VIEWER_SCREENSHOT_DIR, id + ".png") });
        }
        await page.locator("#diagnostic").click();
        if (bike) {
            await page.locator("#target-select").selectOption("side_stand");
            assert.equal(await page.locator("#selected-status").textContent(), "Fault active");
            assert.ok((await page.evaluate(() => window.vehicleViewer.getRenderState())).connections["signal:side_stand"]);
            if (process.env.ECUSIM_VIEWER_SCREENSHOT_DIR) await page.screenshot({ path: path.join(process.env.ECUSIM_VIEWER_SCREENSHOT_DIR, "motorcycle-diagnostic.png") });
        }
    }
    if (process.env.ECUSIM_PROFILE_PACKAGE) {
        const folder = process.env.ECUSIM_PROFILE_PACKAGE;
        const manifest = JSON.parse(await readFile(path.join(folder, "addon.json"), "utf8"));
        const vehicle = manifest.vehicles[0];
        const profile = JSON.parse(await readFile(path.join(folder, vehicle.profile), "utf8"));
        // A circuit branch with a 3D marker carries a simulated ground fault.
        const probe = profile.electrical?.branches.find(b => profile.markers[b.id])?.id;
        const state = { model: { id: vehicle.id, name: vehicle.name, revision: 1 }, running: false,
            vehicle: { simulation: vehicle.simulation, profile, lengthM: profile.parameters.lengthM.value,
                electrical: { branches: (profile.electrical?.branches ?? []).map(b => ({ ...b,
                    dropV: b.id === probe ? 5 : 0, currentA: 2.5, known: true, closed: true,
                    faulted: b.id === probe, blown: false })) } },
            targets: [...Object.keys(profile.markers), "ckp", "tcm"].map(id => ({ id, name: id.toUpperCase(),
                ecu: id.startsWith("wss") || id === "abs" ? "ABS" : "ECM" })),
            ecus: ["ECM", "TCM", "ABS", "BCM", "IPC", "SRS"].map(name => ({ name, state: "ok", dtcCount: 0, confirmed: 0 })),
            sensors: [], faults: [] };
        await page.evaluate(s => window.vehicleViewer.setState(s), state);
        asset = await readFile(path.join(folder, vehicle.model));
        await page.evaluate(async size => {
            const bytes = new Uint8Array(size);
            for (let offset = 0; offset < size; offset += 1024 * 1024) {
                const chunk = atob(await window.readTestModelChunk(offset));
                for (let i = 0; i < chunk.length; i++) bytes[offset + i] = chunk.charCodeAt(i);
            }
            await window.vehicleViewer.loadModelForTest(bytes.buffer);
        }, asset.length);
        assert.equal((await page.evaluate(() => window.vehicleViewer.getRenderState())).modelLoaded, true);
        const size = (await page.evaluate(() => window.vehicleViewer.getRenderState())).modelSize;
        assert.ok(Math.abs(size[2] - profile.parameters.lengthM.value) < .001);
        assert.ok(size[0] > 1.5 && size[0] < 2.5 && size[1] > 1 && size[1] < 2, "the model must be upright at car proportions");
        assert.equal(await page.locator("#profile-status").textContent(), profile.summary);
        await page.locator("#exterior").click();
        if (process.env.ECUSIM_VIEWER_SCREENSHOT_DIR) {
            await page.screenshot({ path: path.join(process.env.ECUSIM_VIEWER_SCREENSHOT_DIR, "profile-exterior.png") });
        }
        await page.locator("#diagnostic").click();
        await page.locator("#target-select").selectOption("ecm");
        assert.ok((await page.locator("#selected-description").textContent()).includes(profile.markers.ecm.note));
        assert.ok((await page.locator("#selected-values").textContent()).includes(profile.markers.ecm.status));
        assert.ok((await page.locator("#selected-values").textContent()).includes(profile.markers.ecm.locator));
        assert.equal(await page.locator('[data-target="ckp"]').count(), 0, "unmapped locations must not get generic markers");
        if (profile.markers.ect) {
            await page.locator("#target-select").selectOption("ect");
            assert.ok((await page.locator("#selected-description").textContent()).includes(profile.markers.ect.note));
            assert.ok((await page.locator("#selected-values").textContent()).includes(profile.markers.ect.locator));
        }
        if (process.env.ECUSIM_VIEWER_SCREENSHOT_DIR) {
            await page.screenshot({ path: path.join(process.env.ECUSIM_VIEWER_SCREENSHOT_DIR, "profile-diagnostic.png") });
        }
        if (probe) {
            await page.locator("#target-select").selectOption(probe);
            const values = await page.locator("#selected-values").textContent();
            assert.match(values, /5.00 V/);
            assert.ok(values.includes(profile.markers[probe].locator));
            assert.ok(values.includes(profile.markers[probe].status));
            assert.equal(await page.locator("#selected-status").textContent(), "Fault active");
            if (process.env.ECUSIM_VIEWER_SCREENSHOT_DIR) await page.screenshot({ path: path.join(process.env.ECUSIM_VIEWER_SCREENSHOT_DIR, "profile-circuit-test.png") });
        }
        console.log("PASS: profile package GLB, profile markers, source inspector, unmapped components");
    }
    assert.deepEqual(errors, []); assert.deepEqual(requests, []);
    console.log("PASS: profile switching, original sedan restoration, rider markers and wiring, local textured GLBs, offline rendering");
} finally { await browser?.close(); await new Promise(resolve => server.close(resolve)); }
