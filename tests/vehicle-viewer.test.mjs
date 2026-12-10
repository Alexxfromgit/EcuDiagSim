import test from "node:test";
import assert from "node:assert/strict";
import { targetsFromSnapshot, visibleTargets, connectionsFromSnapshot, connectionStatus,
    shouldAnimateFlow, locations, SelectionGesture } from "../resources/vehicle-viewer/vehicle-state.js";
import { createVehicleNetwork } from "../resources/vehicle-viewer/vehicle-network.js";
import { createVehicle } from "../resources/vehicle-viewer/vehicle-model.js";
import { createKit } from "../resources/vehicle-viewer/vehicle-parts.js";
import * as THREE from "../resources/vehicle-viewer/vendor/three.module.min.js";
import sedanAsset from "../resources/vehicle-viewer/assets/sedan-mesh.js";

const pointer = (x, y, id = 1) => ({ clientX: x, clientY: y, pointerId: id, button: 0, isPrimary: true });

test("rotation never selects a component, including a drag returning to its origin", () => {
    const gesture = new SelectionGesture();
    gesture.start(pointer(10, 10));
    gesture.move(pointer(80, 40));
    assert.equal(gesture.finish(pointer(10, 10)), false);
    gesture.start(pointer(10, 10));
    assert.equal(gesture.finish(pointer(12, 11)), true);
});

test("cancelled, right-button, and multi-pointer gestures never select", () => {
    const gesture = new SelectionGesture();
    gesture.start(pointer(10, 10));
    gesture.cancel();
    assert.equal(gesture.finish(pointer(10, 10)), false);
    gesture.start({ ...pointer(10, 10), button: 2 });
    assert.equal(gesture.finish(pointer(10, 10)), false);
    gesture.start(pointer(10, 10));
    gesture.start({ ...pointer(20, 20, 2), isPrimary: false });
    assert.equal(gesture.finish(pointer(10, 10)), false);
});

test("live state uses simulation IDs and never invents unfitted equipment", () => {
    const snapshot = {
        targets: [
            { id: "wss_fl", name: "Wheel FL", ecu: "ABS", kind: "Sensors" },
            { id: "ect", name: "Coolant", ecu: "ECM", kind: "Sensors" },
            { id: "abs", name: "ABS controller", ecu: "ABS", kind: "Control units" }
        ],
        sensors: [{ id: "wss_fl", trueValue: 50, value: 0, faulted: true }, { id: "ect", value: 85 }],
        ecus: [{ name: "ABS", diagIndex: 2, state: "fault" }],
        faults: [{ targetId: "wss_fl", type: "Open circuit" }]
    };
    const targets = targetsFromSnapshot(snapshot);
    assert.equal(targets.length, 3);
    assert.equal(targets.some(target => target.id === "srs" || target.id.startsWith("tpms")), false);
    assert.deepEqual(targets[0].position, locations.wss_fl);
    const [x, , z] = targets[0].position, hub = sedanAsset.wheels.fl;
    assert.ok(x < 0 && Math.abs(z - hub[2]) < .2 && Math.abs(x) < Math.abs(hub[0]), "front-left sensor sits inboard at its hub");
    assert.equal(targets[0].sensor.trueValue, 50);
    assert.equal(targets[0].sensor.value, 0);
    assert.equal(targets[2].controller.diagIndex, 2);
    assert.deepEqual(visibleTargets(targets, "ABS", true).map(target => target.id), ["wss_fl", "abs"]);
    const repaired = targetsFromSnapshot({ ...snapshot, sensors: [{ id: "wss_fl", faulted: false }],
        faults: [], ecus: [{ name: "ABS", diagIndex: 2, state: "ok" }] });
    assert.equal(visibleTargets(repaired, "ABS", true).length, 0);
    assert.equal(targets[0].faulted, true, "a repair must not mutate an older snapshot");
});

test("new logical targets remain selectable without inventing a physical location", () => {
    const targets = targetsFromSnapshot({ targets: [{ id: "future_network_fault", kind: "Network" }] });
    assert.equal(targets.length, 1);
    assert.equal(targets[0].position, undefined);
    assert.equal(targets[0].label, "FUTURE_NETWORK_FAULT");
});

function equippedSnapshot() {
    const ecus = ["ECM", "TCM", "ABS", "BCM", "IPC", "SRS"].map(name => ({ name, state: "ok" }));
    const sensors = [{ id: "ect", ecu: "ECM", circuit: "OK" }, { id: "wss_fl", ecu: "ABS", circuit: "OK" },
        { id: "sas", ecu: "ABS", circuit: "OK" }, { id: "yaw", ecu: "ABS", circuit: "OK" },
        { id: "maf", ecu: "ECM", circuit: "OK" }, { id: "o2", ecu: "ECM", circuit: "OK" }];
    const targets = [...ecus.map(ecu => ({ id: ecu.name.toLowerCase(), ecu: ecu.name, kind: "Control units" })),
        ...sensors.map(sensor => ({ id: sensor.id, ecu: sensor.ecu, kind: "Sensors" })),
        ...["fl", "fr", "rl", "rr"].map(wheel => ({ id: "tpms_" + wheel, ecu: "BCM", kind: "Components" })),
        { id: "airbag_driver", ecu: "SRS", kind: "Components" }, { id: "airbag_passenger", ecu: "SRS", kind: "Components" },
        { id: "belt_switch", ecu: "SRS", kind: "Components" }, { id: "oil_pump", ecu: "ECM", kind: "Components" },
        { id: "bulb_low_left", ecu: "BCM", kind: "Components" }, { id: "throttle_body", ecu: "ECM", kind: "Components" }];
    return { ecus, sensors, targets, faults: [], running: true, reducedMotion: false };
}

test("signal topology connects sensors to their fitted controller and represents TPMS as radio", () => {
    const snapshot = equippedSnapshot();
    const links = connectionsFromSnapshot(snapshot);
    assert.equal(links.find(link => link.targetId === "wss_fl").controllerId, "abs");
    assert.equal(links.find(link => link.targetId === "ect").controllerId, "ecm");
    assert.equal(links.find(link => link.targetId === "ect").direction, "inbound");
    assert.equal(links.find(link => link.targetId === "bulb_low_left").direction, "outbound");
    assert.equal(links.find(link => link.targetId === "throttle_body").direction, "outbound");
    assert.equal(links.find(link => link.targetId === "airbag_driver").controllerId, "srs");
    assert.equal(links.filter(link => link.kind === "radio").length, 4);
    assert.equal(links.some(link => link.targetId === "tpms_fl" && link.kind === "signal"), false);
    assert.equal(links.some(link => link.targetId === "oil_pump"), false, "mechanical pump failure must not acquire an invented lead");
    for (const link of links) assert.ok(locations[link.targetId] && locations[link.controllerId]);
});

test("fault semantics stop broken circuits and CAN bus-off, but preserve a controller's local sampling", () => {
    const snapshot = equippedSnapshot();
    snapshot.sensors[0].faulted = true;
    snapshot.sensors[0].circuit = "Open circuit";
    snapshot.ecus.find(ecu => ecu.name === "ABS").state = "busoff";
    let links = connectionsFromSnapshot(snapshot);
    assert.equal(connectionStatus(links.find(link => link.id === "signal:ect"), snapshot).active, false);
    assert.equal(connectionStatus(links.find(link => link.id === "signal:wss_fl"), snapshot).active, true);
    assert.equal(connectionStatus(links.find(link => link.id === "can:abs"), snapshot).active, false);
    snapshot.sensors[0].circuit = "OK";
    links = connectionsFromSnapshot(snapshot);
    assert.equal(connectionStatus(links.find(link => link.id === "signal:ect"), snapshot).active, true, "an offset signal still reaches its ECU");
    snapshot.faults = [{ targetId: "can_bus" }];
    assert.ok(links.filter(link => link.kind === "can").every(link => !connectionStatus(link, snapshot).active));
    snapshot.ecus.find(ecu => ecu.name === "ECM").state = "sleep";
    links = connectionsFromSnapshot(snapshot);
    assert.equal(connectionStatus(links.find(link => link.id === "signal:ect"), snapshot).active, false);
});

test("removing equipment disposes its paths, hides physical parts and clears their data pulses", () => {
    const snapshot = equippedSnapshot();
    const network = createVehicleNetwork();
    const vehicle = createVehicle();
    network.setView({ visibleIds: new Set(snapshot.targets.map(target => target.id)) });
    network.applyState(snapshot); vehicle.applyState(snapshot);
    assert.equal(vehicle.parts.get("airbag_driver").visible, true);
    assert.equal(vehicle.parts.get("maf").visible, true);
    assert.equal(network.summary().radio, 4);
    const first = network.pulses.instanceMatrix.array.slice(0, 16);
    network.advance(.25);
    assert.notDeepEqual(network.pulses.instanceMatrix.array.slice(0, 16), first);
    const removed = new Set(["srs", "airbag_driver", "airbag_passenger", "belt_switch", "maf", "o2", "sas", "yaw",
        "tpms_fl", "tpms_fr", "tpms_rl", "tpms_rr"]);
    const base = { ...snapshot, ecus: snapshot.ecus.filter(ecu => ecu.name !== "SRS"),
        sensors: snapshot.sensors.filter(sensor => !removed.has(sensor.id)), targets: snapshot.targets.filter(target => !removed.has(target.id)) };
    network.applyState(base); vehicle.applyState(base);
    assert.equal(vehicle.parts.get("airbag_driver").visible, false);
    assert.equal(vehicle.parts.get("maf").visible, false);
    assert.equal(vehicle.parts.get("yaw").visible, false);
    assert.equal(network.summary().radio, 0);
    assert.ok([...network.records.values()].every(record => !removed.has(record.edge.targetId)));
    network.setView({ wires: false });
    assert.equal(network.pulses.count, 0);
    assert.equal(network.hasActiveFlow(), false);
    const bounds = new THREE.Box3().setFromObject(vehicle.shell).getSize(new THREE.Vector3());
    assert.ok(bounds.z > 4.8 && bounds.y < 1.3, "the body must retain low, full-size sedan proportions");
    vehicle.root.traverse(object => {
        if (object.isMesh) assert.ok(object.geometry.attributes.position.array.every(Number.isFinite), "geometry must remain finite");
    });
});

test("data flow respects simulation pause, reduced motion, visibility and the viewer switch", () => {
    assert.equal(shouldAnimateFlow({ running: true }), true);
    assert.equal(shouldAnimateFlow({ running: false }), false);
    assert.equal(shouldAnimateFlow({ running: true, reducedMotion: true }), false);
    assert.equal(shouldAnimateFlow({ running: true }, false), false);
    assert.equal(shouldAnimateFlow({ running: true }, true, false), false);
});

test("CAN pulses require newly transmitted frames and clear on reset or power loss", () => {
    const state = equippedSnapshot();
    state.vehicle = { transmittedFrames: { ECM: 10, ABS: 20 } };
    const network = createVehicleNetwork();
    network.setView({ visibleIds: new Set(state.targets.map(t => t.id)) });
    network.applyState(state);
    const ecm = network.records.get("can:ecm");
    assert.equal(ecm.events.length, 0, "initial totals must not invent an event");
    network.applyState(state);
    assert.equal(ecm.events.length, 0);
    state.vehicle.transmittedFrames.ECM += 4; network.applyState(state);
    assert.equal(ecm.events.length, 1, "a display batch represents new real frames");
    network.advance(.05); assert.ok(ecm.events[0] > 0);
    network.advance(10); assert.equal(ecm.events.length, 0);
    state.vehicle.transmittedFrames.ECM++; network.applyState(state);
    state.ecus[0].state = "nopower"; network.applyState(state);
    assert.equal(ecm.events.length, 0);
    state.ecus[0].state = "ok"; state.vehicle.transmittedFrames.ECM = 0; network.applyState(state);
    assert.equal(ecm.events.length, 0, "a reset must not replay old activity");
});

test("physical component circuits stop flow on opens/shorts, including deployed squibs, and resume after repair", () => {
    const state = equippedSnapshot();
    // Native Component targets have no sensor object and fault.type is a human-readable label.
    state.faults = [{ targetId: "airbag_driver", type: "Open circuit" }];
    state.vehicle = { componentCircuits: { airbag_driver: "open", airbag_passenger: "short_gnd", belt_switch: "open", bulb_low_left: "open" } };
    const network = createVehicleNetwork();
    network.setView({ visibleIds: new Set(state.targets.map(target => target.id)) });
    network.applyState(state);
    for (const id of Object.keys(state.vehicle.componentCircuits)) {
        const record = network.records.get("signal:" + id);
        assert.equal(record.active, false, id);
        assert.equal(connectionStatus(record.edge, state).faulted, true, id);
        assert.equal(targetsFromSnapshot(state).find(target => target.id === id).faulted, true, id);
    }
    state.faults = []; // a deployed squib is open without an injected fault
    network.applyState(state);
    assert.equal(network.records.get("signal:airbag_driver").active, false);
    state.vehicle.componentCircuits = Object.fromEntries(Object.keys(state.vehicle.componentCircuits).map(id => [id, "ok"]));
    network.applyState(state);
    for (const id of Object.keys(state.vehicle.componentCircuits)) assert.equal(network.records.get("signal:" + id).active, true, id);
    state.faults = [{ targetId: "throttle_body", type: "Not configured" }];
    network.applyState(state);
    assert.equal(network.records.get("signal:throttle_body").active, true, "a missing adaptation must not invent a broken wire");
});

test("sedan actuators reflect the outputs, without coupling high beam to a failed dipped bulb", () => {
    const car = createVehicle();
    const state = equippedSnapshot();
    state.vehicle = { lowBeam: true, highBeam: true, parkLamps: true, bulbLowLeftOpen: true,
        turnLeftLamp: true, turnRightLamp: false, braking: true, reversing: true, doors: [true, false, true, false],
        roadWheelAngle: 12, steering: 180, tyres: [1, 2.4, 2.4, 2.4], throttle: 80, fuel: 12,
        seatBelt: true, airbagFired: [true, false], wheels: [40, 40, 0, 40], velocity: -40 };
    car.applyState(state);
    const on = key => car.lights.get(key).every(mesh => mesh.userData.on);
    assert.equal(on("low:l"), false); assert.equal(on("low:r"), true);
    for (const key of ["high:l", "high:r", "park:l", "tail:r", "stop:center", "reverse:l", "reverse:r", "mirror:l", "turn:l"]) assert.equal(on(key), true, key);
    for (const key of ["turn:r", "mirror:r"]) assert.equal(on(key), false, key);
    Object.assign(state.vehicle, { lowBeamLeft: true, lowBeamRight: false, highBeamLeft: true, highBeamRight: false });
    car.applyState(state);
    assert.equal(on("low:l"), true); assert.equal(on("low:r"), false);
    assert.equal(on("high:l"), true); assert.equal(on("high:r"), false);
    Object.assign(state.vehicle, { parkLeft: false, parkRight: true, tailLamps: false, braking: false });
    car.applyState(state);
    assert.equal(on("park:l"), false);
    assert.equal(on("park:r"), true);
    assert.equal(on("tail:l"), false);
    assert.equal(on("tail:r"), false);
    state.vehicle.braking = true;
    car.applyState(state);
    assert.equal(on("tail:l"), true);
    assert.equal(on("tail:r"), true);
    assert.deepEqual([...car.doorPivots.values()].map(p => p.rotation.y), [-1.1, 0, -1.1, 0]);
    assert.ok(Math.abs(car.wheels[0].rotation.y - 12 * Math.PI / 180) < 1e-8);
    assert.equal(car.wheels[2].rotation.y, 0);
    assert.equal(car.belt.visible, true); assert.deepEqual(car.bags.map(b => b.visible), [true, false]);
    assert.equal(car.fuel.scale.y, 12 / 55);
    assert.equal(car.hasMotion(state), true); assert.equal(car.hasMotion({ ...state, running: false }), false);
    car.advance(.01);
    assert.ok(car.wheelSpinners[0].rotation.x > 0, "reversing turns the top of the wheel rearwards (+X rotation)");
    assert.equal(car.wheelSpinners[2].rotation.x, 0, "a locked wheel must not roll");
    car.applyState({ ...state, targets: [], vehicle: {} });
    assert.equal(car.belt.visible, false); assert.deepEqual(car.bags.map(b => b.visible), [false, false]);
    assert.ok([...car.lights.values()].flat().every(mesh => !mesh.userData.on));
});

test("prepared sedan keeps real proportions and splits whole doors along the modelled shut lines", () => {
    const [width, height, length] = sedanAsset.dimensions;
    assert.ok(Math.abs(length - 4.96) < 1e-6 && width > 1.8 && width < 1.95);
    assert.ok(height > 1.38 && height < 1.44, "greenhouse lift only; no uniform vertical stretch");
    const parts = door => sedanAsset.parts.filter(part => part.door === door);
    const names = door => new Set(parts(door).map(part => sedanAsset.materials[part.material].name));
    for (const door of ["fl", "fr", "rl", "rr"]) {
        // Skin, glass, frame and handle/beltline trim all travel with the door.
        for (const material of ["Paint 1 Base", "Glass", "GlossBlack", "Chrome"]) assert.ok(names(door).has(material), door + " " + material);
        const bounds = parts(door).reduce((box, part) => box.union(new THREE.Box3().setFromArray(part.bounds)), new THREE.Box3());
        // The front window frame carries the B-pillar trim; the rear door ends at the C-pillar.
        const [zMin, zMax] = door.startsWith("f") ? [-1.02, .25] : [.05, 1.32];
        assert.ok(bounds.min.z >= zMin && bounds.max.z <= zMax, `${door} must stay between its shut lines`);
        assert.ok(bounds.min.y > .3, `${door} must not take the sill`);
        const hinge = sedanAsset.doors[door];
        const skin = parts(door).find(part => part.material === 0);
        assert.ok(Math.abs(hinge[2] - skin.bounds[2]) < 1e-6 && Math.sign(hinge[0]) === (door.endsWith("l") ? -1 : 1), `${door} hinge on its leading edge`);
    }
    // The side mirror is one island and must not be torn between the front door and the body.
    const mirror = part => part.material === 0 && part.bounds[1] > .88 && part.bounds[4] < 1.08 && Math.abs(part.bounds[0]) > .7;
    assert.equal(sedanAsset.parts.filter(part => !part.door && !part.wheel && mirror(part)).length, 0);
    // The rear wheel arch trim stays on the body.
    assert.ok(parts("rl").concat(parts("rr")).every(part => part.material !== 2 || part.bounds[5] < 1.0));
});

test("wheels roll forwards at exactly the simulated speed, independently per wheel", () => {
    const car = createVehicle();
    const radius = sedanAsset.wheels.fl[1];
    const roll = (wheels, velocity, seconds) => {
        car.applyState({ running: true, vehicle: { wheels, velocity } });
        const before = car.wheelSpinners.map(spinner => spinner.rotation.x);
        car.advance(seconds);
        return car.wheelSpinners.map((spinner, i) => spinner.rotation.x - before[i]);
    };
    // 36 km/h = 10 m/s: 0.1 s rolls 1 m, i.e. 1 / radius radians.
    const forward = roll([36, 36, 36, 36], 36, .1);
    const radii = ["fl", "fr", "rl", "rr"].map(id => sedanAsset.wheels[id][1]);
    forward.forEach((delta, i) => assert.ok(Math.abs(delta + 1 / radii[i]) < 1e-9, "forward is a negative X rotation of distance / radius"));
    // The top of a forward-rolling wheel moves towards the front of the car (-Z).
    const top = new THREE.Vector3(0, radius, 0).applyAxisAngle(new THREE.Vector3(1, 0, 0), forward[0] * .01);
    assert.ok(top.z < 0, "the top of the wheel moves forwards");
    // Twice the speed turns twice as far; each wheel uses its own speed; a locked wheel stays still.
    const mixed = roll([72, 36, 0, 18], 40, .05);
    assert.ok(Math.abs(mixed[0] / mixed[1] - 2) < 1e-6 && Math.abs(mixed[3] / mixed[1] - .5) < 1e-6);
    assert.equal(mixed[2], 0);
    // Reversing at the same speed turns the other way by the same amount.
    const reverse = roll([36, 36, 36, 36], -36, .1);
    reverse.forEach((delta, i) => assert.ok(Math.abs(delta - 1 / radii[i]) < 1e-9));
});

test("procedural parts are built at their stated size, so placements and sensor anchors stay true", () => {
    const kit = createKit(), material = new THREE.MeshBasicMaterial();
    const size = mesh => new THREE.Box3().setFromObject(mesh).getSize(new THREE.Vector3()).toArray();
    // The bevel must not grow a rounded box by its radius (a 10 cm bolster was 17 cm wide).
    for (const [dimensions, roundness] of [[[.5, .09, .52], .3], [[.10, .08, .48], .45], [[.34, .27, .66], .12]])
        size(kit.rounded(dimensions, [0, 0, 0], material, undefined, roundness)).forEach((value, i) => assert.ok(Math.abs(value - dimensions[i]) < 1e-6, `${dimensions} axis ${i}: ${value}`));
    const profile = new THREE.Box3().setFromObject(kit.profile([[0, 0], [1, 0], [1, .5], [0, .5]], .3, material));
    assert.deepEqual([profile.min, profile.max].map(v => v.toArray().map(x => Math.round(x * 1e6) / 1e6)), [[-.15, 0, 0], [.15, .5, 1]]);
});


test("motorcycle topology uses its two wheel positions and rider wiring, then restores sedan routing", () => {
    const snapshot = { vehicle: { simulation: "motorcycle" },
        targets: [{ id: "wss_fl", ecu: "ABS" }, { id: "wss_rl", ecu: "ABS" },
            { id: "side_stand", ecu: "ECM" }, { id: "ecm", ecu: "ECM" }, { id: "abs", ecu: "ABS" }],
        sensors: [{ id: "wss_fl" }, { id: "wss_rl" }, { id: "side_stand", circuit: "open" }],
        ecus: [{ name: "ECM", state: "ok" }, { name: "ABS", state: "ok" }] };
    const targets = targetsFromSnapshot(snapshot);
    assert.equal(targets.find(t => t.id === "wss_fl").position[0], -.08);
    assert.ok(targets.find(t => t.id === "side_stand").position);
    const network = createVehicleNetwork();
    network.applyState(snapshot);
    assert.equal(network.records.size, 5);
    assert.equal(network.records.get("signal:side_stand").active, false);
    for (const record of network.records.values()) {
        for (let i = 0; i <= 10; i++) {
            const p = record.curve.getPointAt(i / 10);
            assert.ok(Number.isFinite(p.x) && Math.abs(p.x) < .5, "bike wiring stays on the bike");
        }
    }
    network.applyState({ ...snapshot, vehicle: { simulation: "automatic-car" } });
    assert.deepEqual(network.records.get("signal:wss_fl").edge.from, locations.wss_fl);
});


test("profile markers use sourced positions and leave unmapped components in the list", () => {
    const snapshot = { vehicle: { simulation: "automatic-car", profile: { profileVersion: 1,
        markers: { ecm: { value: [-.6, .75, -1.62], status: "estimated", source: "repair", locator: "397", note: "PCM area" } } } },
        targets: [{ id: "ecm", ecu: "ECM" }, { id: "ect", ecu: "ECM" }], ecus: [{ name: "ECM" }] };
    const targets = targetsFromSnapshot(snapshot);
    assert.deepEqual(targets[0].position, [-.6, .75, -1.62]);
    assert.equal(targets[0].locationInfo.status, "estimated");
    assert.equal(targets[1].position, undefined);
    assert.equal(targets.length, 2);
    assert.equal(connectionsFromSnapshot(snapshot).some(c => c.targetId === "ect"), false);
});

test("network geometry refreshes when a profile changes a component location", () => {
    const network = createVehicleNetwork();
    const snapshot = { vehicle: { simulation: "automatic-car", profile: { profileVersion: 1,
        markers: { ecm: { value: [-.6, .75, -1.62] } } } },
        targets: [{ id: "ecm", ecu: "ECM" }], ecus: [{ name: "ECM", state: "ok" }] };
    network.applyState(snapshot);
    const before = network.records.get("can:ecm");
    const moved = structuredClone(snapshot);
    moved.vehicle.profile.markers.ecm.value = [.4, .8, -1.1];
    network.applyState(moved);
    const after = network.records.get("can:ecm");
    assert.notEqual(before, after);
    assert.deepEqual(after.edge.from, [.4, .8, -1.1]);
});

test("electrical branches expose measurements and automatic fuse faults without invented harness leads", () => {
    const branch = { id: "el_pump_f9", dropV: 12, currentA: 0, known: true, blown: true, faulted: true };
    const snapshot = { vehicle: { simulation: "automatic-car", electrical: { branches: [branch] },
        profile: { profileVersion: 2, markers: { el_pump_f9: { value: [-.6, .5, -.7] } } } },
        targets: [{ id: "el_pump_f9", ecu: "ECM" }], ecus: [{ name: "ECM", state: "ok" }] };
    const target = targetsFromSnapshot(snapshot)[0];
    assert.equal(target.electrical, branch);
    assert.equal(target.faulted, true);
    assert.deepEqual(target.position, [-.6, .5, -.7]);
    assert.deepEqual(connectionsFromSnapshot(snapshot), []);
});

test("add-on model attribution tolerates any JSON in glTF extras", async () => {
    const { modelCredit } = await import("../resources/vehicle-viewer/vehicle-state.js");
    for (const extras of [undefined, null, 7, "x", { author: { name: "Someone" }, license: ["CC-BY-4.0"], title: 7 }]) {
        assert.equal(modelCredit(extras).text, "Local model · see source license");
        assert.equal(typeof modelCredit(extras).detail, "string");
    }
    const named = modelCredit({ author: "Jane Doe (studio)", license: "CC-BY-4.0 (link)", title: "Bike", source: { url: 1 } });
    assert.equal(named.text, "Jane Doe · CC BY 4.0");
    assert.equal(named.detail, "Bike · Jane Doe (studio) · CC-BY-4.0 (link)");
});

// Review finding: a profile model was scaled to its length, but the camera kept framing a 4.8 m car.
test("profile model framing follows the normalized model", async () => {
    // GLTFLoader imports the bare specifier "three", which the page maps with an import map.
    const three = new URL("../resources/vehicle-viewer/vendor/three.module.min.js", import.meta.url).href;
    const nodeModule = await import("node:module");
    if (nodeModule.registerHooks) nodeModule.registerHooks({ resolve: (specifier, context, next) => next(specifier === "three" ? three : specifier, context) });
    else nodeModule.register("data:text/javascript," + encodeURIComponent(
        `export const resolve = (specifier, context, next) => next(specifier === "three" ? ${JSON.stringify(three)} : specifier, context);`));
    const { createProfileVehicle, fitModelDistance } = await import("../resources/vehicle-viewer/profile-model.js");
    // One triangle 2 m wide, 1 m high and 4 m long, in a self-contained GLB.
    const bin = Buffer.from(new Float32Array([-1, 0, -2, 1, 1, -2, 0, .5, 2]).buffer);
    const json = Buffer.from(JSON.stringify({ asset: { version: "2.0" }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ mesh: 0 }],
        meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
        accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: "VEC3", min: [-1, 0, -2], max: [1, 1, 2] }],
        bufferViews: [{ buffer: 0, byteLength: bin.length }], buffers: [{ byteLength: bin.length }] }));
    const pad = (data, fill) => Buffer.concat([data, Buffer.alloc(-data.length % 4 & 3, fill)]);
    const chunk = (data, type) => { const header = Buffer.alloc(8); header.writeUInt32LE(data.length, 0); header.writeUInt32LE(type, 4); return Buffer.concat([header, data]); };
    const body = Buffer.concat([chunk(pad(json, 0x20), 0x4E4F534A), chunk(pad(bin, 0), 0x004E4942)]);
    const header = Buffer.alloc(12); header.writeUInt32LE(0x46546c67, 0); header.writeUInt32LE(2, 4); header.writeUInt32LE(12 + body.length, 8);
    const glb = Buffer.concat([header, body]);

    const vehicle = createProfileVehicle("automatic-car", null, 12);
    assert.deepEqual(vehicle.bounds, [1.0, 1.5, 2.4], "the placeholder keeps its own framing");
    await vehicle.load(glb.buffer.slice(glb.byteOffset, glb.byteOffset + glb.length));
    const [halfWidth, height, halfLength] = vehicle.bounds;
    assert.ok(Math.abs(halfLength - 6) < 1e-6, `half length ${halfLength}`);
    assert.ok(Math.abs(halfWidth - 3) < 1e-6 && Math.abs(height - 3) < 1e-6, `${halfWidth} x ${height}`);

    const camera = new THREE.PerspectiveCamera(40, .4, .05, 400);
    camera.setViewOffset(320, 800, 0, 36, 320, 800);
    const target = new THREE.Vector3(0, height / 2, 0);
    const side = new THREE.Vector3(-8, 1.8, 0).normalize();
    const distance = fitModelDistance(camera, target, side, vehicle.bounds);
    assert.ok(distance > 5 * Math.hypot(...vehicle.bounds), "a narrow stage needs more zoom-out than the model-only limit");
    camera.position.copy(target).addScaledVector(side, distance);
    camera.lookAt(target);
    camera.updateMatrixWorld();
    for (const x of [-halfWidth, halfWidth]) for (const y of [0, height]) for (const z of [-halfLength, halfLength]) {
        const projected = new THREE.Vector3(x, y, z).project(camera);
        assert.ok(Math.abs(projected.x) <= .900001 && Math.abs(projected.y) <= .900001);
    }
});
