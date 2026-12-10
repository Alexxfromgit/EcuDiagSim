import * as THREE from "./vendor/three.module.min.js";
import { GLTFLoader } from "./vendor/GLTFLoader.js";
import { isMotorcycle, locationsFor, modelCredit } from "./vehicle-state.js";

// Fit the grounded model's bounding box within 90% of the viewport, including the camera's
// view offset. Measure corners along the preset's camera axes before choosing the distance.
export function fitModelDistance(camera, target, direction, [halfWidth, height, halfLength]) {
    const oriented = camera.clone();
    oriented.position.copy(target).add(direction);
    oriented.lookAt(target);
    const inverse = oriented.quaternion.invert();
    const projection = camera.projectionMatrix.elements;
    const margin = .9;
    const corner = new THREE.Vector3();
    let distance = 0;
    for (const x of [-halfWidth, halfWidth]) {
        for (const y of [0, height]) {
            for (const z of [-halfLength, halfLength]) {
                corner.set(x, y, z).sub(target).applyQuaternion(inverse);
                const horizontal = projection[0] * corner.x;
                const vertical = projection[5] * corner.y;
                const depth = Math.max(camera.near,
                    horizontal / (margin + projection[8]), -horizontal / (margin - projection[8]),
                    vertical / (margin + projection[9]), -vertical / (margin - projection[9]));
                distance = Math.max(distance, corner.z + depth);
            }
        }
    }
    return distance;
}

// An add-on vehicle: a procedural placeholder of its simulation's class until its GLB is loaded.
// These assemblies annotate the training simulation; they are not OEM CAD or service locations.
export function createProfileVehicle(simulation, profile = null, lengthM = null) {
    const bike = isMotorcycle(simulation);
    const root = new THREE.Group(), shell = new THREE.Group(), components = new THREE.Group();
    root.name = simulation; root.add(shell, components);
    let diagnosticMode = true, snapshot = {}, loaded = false, credit = { text: "EcuDiagSim training geometry", detail: "Procedural training model" };
    // Camera framing: half width, height and half length of the placeholder, then of the loaded model.
    let frame = bike ? [.48, 1.35, 1.18] : [1.0, 1.5, 2.4];
    const originals = new Map();
    const box = (size, position, color, parent = shell) => {
        const mesh = new THREE.Mesh(new THREE.BoxGeometry(...size), new THREE.MeshStandardMaterial({ color, roughness: .4, metalness: .35 }));
        mesh.position.set(...position); mesh.castShadow = mesh.receiveShadow = true; parent.add(mesh); return mesh;
    };
    if (bike) {
        box([.32, .36, 1.15], [0, .63, 0], 0xb72e3b);
        box([.30, .08, .60], [0, .83, .38], 0x171d24);
        box([.64, .04, .08], [0, .98, -.48], 0x9fa6ad);
        for (const z of [-.72, .72]) {
            const tyre = new THREE.Mesh(new THREE.TorusGeometry(.25, .07, 12, 32), new THREE.MeshStandardMaterial({ color: 0x171a1f }));
            tyre.rotation.y = Math.PI / 2; tyre.position.set(0, .32, z); shell.add(tyre);
        }
    } else {
        box([1.8, .55, 4.5], [0, .6, 0], 0xe0e2e4);
        box([1.55, .6, 2.4], [0, 1.13, .2], 0x243340);
        for (const x of [-.82, .82]) for (const z of [-1.4, 1.35]) {
            const tyre = new THREE.Mesh(new THREE.CylinderGeometry(.32, .32, .22, 24), new THREE.MeshStandardMaterial({ color: 0x171a1f }));
            tyre.rotation.z = Math.PI / 2; tyre.position.set(x, .32, z); shell.add(tyre);
        }
    }
    const positions = profile?.profileVersion
        ? Object.fromEntries(Object.entries(profile.markers ?? {}).map(([id, record]) => [id, record.value]))
        : locationsFor(simulation);
    const parts = new Map();
    for (const id of ["ecm", "abs", "bcm", "ipc", "ckp", "ect", "tps", "eop", "fls", "gear_position", "side_stand", "clutch_switch", "engine_stop", "tilt"]) {
        if (!positions[id]) continue;
        const controller = ["ecm", "abs", "bcm", "ipc"].includes(id);
        parts.set(id, box(controller ? [.12, .07, .13] : [.045, .045, .045], positions[id], controller ? 0x485a70 : 0x53bfb2, components));
    }
    // Engine block remains visible beneath the faded fairing/body for diagnostics.
    box(bike ? [.35, .32, .38] : [.64, .36, .48], bike ? [0, .50, -.15] : [0, .55, -1.6], 0x68727b, components);
    function remember() {
        shell.traverse(object => {
            if (!object.isMesh) return;
            for (const material of Array.isArray(object.material) ? object.material : [object.material]) {
                if (!originals.has(material)) originals.set(material, { opacity: material.opacity, transparent: material.transparent, depthWrite: material.depthWrite });
            }
        });
    }
    function diagnostic(on) {
        diagnosticMode = on;
        components.visible = on;
        for (const [material, original] of originals) {
            material.opacity = on ? original.opacity * .18 : original.opacity;
            material.transparent = on || original.transparent;
            material.depthWrite = on ? false : original.depthWrite;
            material.needsUpdate = true;
        }
    }
    function applyState(next) {
        snapshot = next;
        const ids = new Set((next.targets ?? []).map(t => t.id));
        const faults = new Set((next.faults ?? []).map(f => f.targetId));
        for (const [id, mesh] of parts) {
            mesh.visible = ids.has(id);
            mesh.material.emissive.set(faults.has(id) ? 0x9b3d08 : 0x000000);
        }
    }
    async function load(buffer) {
        // Only self-contained GLBs: loading a model cannot fetch arbitrary external URLs.
        const header = new DataView(buffer);
        if (header.getUint32(0, true) !== 0x46546c67 || header.getUint32(4, true) !== 2 || header.getUint32(8, true) !== buffer.byteLength)
            throw new Error("Expected a complete binary glTF 2.0 model");
        const json = JSON.parse(new TextDecoder().decode(new Uint8Array(buffer, 20, header.getUint32(12, true))));
        if ((json.buffers ?? []).some(b => b.uri && !b.uri.startsWith("data:")) || (json.images ?? []).some(i => i.uri && !i.uri.startsWith("data:")))
            throw new Error("Use a self-contained GLB with embedded textures");
        const manager = new THREE.LoadingManager();
        manager.setURLModifier(url => {
            if (!url.startsWith("blob:") && !url.startsWith("data:")) throw new Error("External model resources are disabled");
            return url;
        });
        const gltf = await new GLTFLoader(manager).parseAsync(buffer, "");
        credit = modelCredit(json.asset?.extras);
        const imported = new THREE.Group();
        imported.add(gltf.scene);
        const rotation = profile?.modelRotationDeg?.value;
        if (rotation) imported.rotation.set(...rotation.map(THREE.MathUtils.degToRad));
        // Preserve authored transforms and materials; normalize units, ground and heading only.
        let bounds = new THREE.Box3().setFromObject(imported), size = bounds.getSize(new THREE.Vector3());
        if (!rotation && size.x > size.z) imported.rotation.y += Math.PI / 2;
        imported.updateMatrixWorld(true);
        bounds.setFromObject(imported); size = bounds.getSize(new THREE.Vector3());
        if (!Number.isFinite(size.z) || size.z <= 0) { disposeObject(imported); throw new Error("Model has no visible geometry"); }
        imported.scale.multiplyScalar((lengthM ?? (bike ? 2.1 : 4.6)) / size.z);
        imported.updateMatrixWorld(true); bounds.setFromObject(imported);
        const center = bounds.getCenter(new THREE.Vector3());
        imported.position.add(new THREE.Vector3(-center.x, -bounds.min.y, -center.z));
        imported.updateMatrixWorld(true); bounds.setFromObject(imported);
        imported.traverse(object => { if (object.isMesh) { object.castShadow = true; object.receiveShadow = true; } });
        for (const child of [...shell.children]) { shell.remove(child); disposeObject(child); }
        originals.clear(); shell.add(imported); loaded = true;
        frame = [Math.max(-bounds.min.x, bounds.max.x), bounds.max.y, Math.max(-bounds.min.z, bounds.max.z)];
        remember(); diagnostic(diagnosticMode); applyState(snapshot);
    }
    remember(); diagnostic(true);
    return { root, shell, parts, load, diagnostic, applyState, hasMotion: () => false, advance() {},
        get loaded() { return loaded; }, get credit() { return credit; }, get bounds() { return frame; } };
}

export function disposeObject(root) {
    const geometries = new Set(), materials = new Set(), textures = new Set();
    root.traverse(object => {
        if (object.geometry) geometries.add(object.geometry);
        for (const material of object.material ? (Array.isArray(object.material) ? object.material : [object.material]) : []) {
            materials.add(material);
            for (const value of Object.values(material)) if (value?.isTexture) textures.add(value);
        }
    });
    for (const g of geometries) g.dispose();
    for (const m of materials) m.dispose();
    for (const t of textures) { t.dispose(); t.image?.close?.(); }
}
