"""Validate data-only vehicle profiles. Bounds are shared with the C++ loader."""
import json
import math
from pathlib import Path
import re

RULES = json.loads((Path(__file__).resolve().parents[1] /
                   "resources/vehicle-profiles/parameter-rules.json").read_text(encoding="utf-8"))
# Manufacturer-specific trouble codes a profile may assign; shared with the C++ circuit loader.
DTC_RULES = json.loads((Path(__file__).resolve().parents[1] /
                       "resources/vehicle-profiles/dtc-rules.json").read_text(encoding="utf-8"))
DTC_CODE = re.compile(DTC_RULES["pattern"] + r"\Z")
IDENTIFIER = re.compile(r"[a-z0-9][a-z0-9_-]{0,63}\Z")
# Shared with src/core/vehicle/VehicleParameters.h (kRevLimiterOvershootRpm, kMaxProfileAirGps).
REV_LIMITER_OVERSHOOT_RPM = 200
MAX_PROFILE_AIR_GPS = 500
# kMaxProfileSpeedKph and kMaxProfileFuelLph: within the 400 km/h wheel speed sensors and CAN FuelRate.
MAX_PROFILE_SPEED_KPH = 380
MAX_PROFILE_FUEL_LPH = 640
# Wired sensor defaults from Sensor::Config.
DEFAULT_SENSOR_LOW_V = 0.08
DEFAULT_SENSOR_HIGH_V = 4.92


def max_geared_speed_kph(p):
    """VehicleParameters.h maxGearedSpeedKph: the tallest gear, forward or reverse (0: none), at the rev limiter."""
    tallest = p["ratios"][-1]
    if p["reverseRatio"] > 0:
        tallest = min(tallest, p["reverseRatio"])
    return (p["redlineRpm"] + REV_LIMITER_OVERSHOOT_RPM) / 60.0 / p["finalDrive"] / tallest \
        * 2.0 * math.pi * p["wheelRadiusM"] * 3.6


def max_fuel_rate_lph(p):
    """VehicleParameters.h maxEngineFuelRateLph: full load up to the rev limiter, plant fuel model."""
    most = 0.0
    rpm = 0.0
    while rpm <= p["redlineRpm"] + REV_LIMITER_OVERSHOOT_RPM:
        x = (rpm - p["peakTorqueRpm"]) / p["torqueSpanRpm"]
        torque = 0.0 if rpm > p["redlineRpm"] else max(0.0, p["peakTorqueNm"] * (1.0 - x * x))
        if rpm < p["idleHoldRpm"]:
            torque = max(torque, p["idleHoldTorqueNm"])
        power_kw = max(0.0, torque) * rpm * 2.0 * math.pi / 60.0 / 1000.0
        most = max(most, 0.25 * rpm / p["idleRpm"] + 0.30 * power_kw)
        rpm += 1.0
    return most


def text(value):
    return isinstance(value, str) and bool(value.strip()) and len(value) <= 2000 \
        and all(ord(c) >= 32 or c == "\n" for c in value)


def number(value):
    return type(value) is int or (type(value) is float and math.isfinite(value))


def validate_profile(profile, simulation):
    """Raises ValueError; does not interpret an estimate as manufacturer data."""
    def require(condition, message):
        if not condition:
            raise ValueError(message)

    version = profile.get("profileVersion")
    require(number(version) and version in (1, 2)
            and profile.get("simulation") == simulation and text(profile.get("summary")),
            "Invalid profile version, simulation or summary")
    require(set(profile) <= {"profileVersion", "simulation", "summary", "sources", "parameters", "markers", "modelRotationDeg", "electrical"},
            "Unknown profile field")
    for key in ("sources", "parameters", "markers"):
        require(isinstance(profile.get(key), dict), f"{key} must be an object")
    sources = profile["sources"]
    require(1 <= len(sources) <= 64, "Supply 1-64 sources")
    for key, source in sources.items():
        require(bool(IDENTIFIER.fullmatch(key)) and isinstance(source, dict)
                and set(source) == {"title", "reference"} and all(text(v) for v in source.values()),
                f"Invalid source: {key}")

    def record(entry):
        return isinstance(entry, dict) and set(entry) == {"value", "status", "source", "locator", "note"} \
            and entry.get("status") in ("documented", "derived", "estimated") \
            and isinstance(entry.get("source"), str) and entry["source"] in sources \
            and text(entry.get("locator")) and text(entry.get("note"))

    parameters = profile["parameters"]
    values = {}
    for key, entry in parameters.items():
        require(record(entry), f"Missing parameter evidence: {key}")
        value = entry.get("value")
        if key == "ratios":
            require(isinstance(value, list) and 1 <= len(value) <= 6
                    and all(number(v) and .1 <= v <= 15 for v in value)
                    and all(a > b for a, b in zip(value, value[1:])), "Invalid forward ratios")
        else:
            require(key in RULES and number(value) and RULES[key][0] <= value <= RULES[key][1],
                    f"Unknown or out-of-range parameter: {key}")
        values[key] = value
    # The simulation's defaults (src/core/vehicle/VehicleParameters.h). idleHoldRpm and fuelCutRpm
    # are not profile parameters; a profile inherits them.
    bike = simulation == "motorcycle"
    defaults = {"tankL": 15 if bike else 55,
                "startFuelL": 12 if bike else 40,
                "lowFuelL": 3 if bike else 7,
                "displacementL": 0.649 if bike else 2.0,
                "idleRpm": 1300 if bike else 800,
                "idleHoldRpm": 1600 if bike else 1100,
                "fuelCutRpm": 1900 if bike else 1300,
                "redlineRpm": 12000 if bike else 6200,
                "peakTorqueNm": 64 if bike else 260,
                "peakTorqueRpm": 8500 if bike else 3800,
                "torqueSpanRpm": 11000 if bike else 5200,
                "idleHoldTorqueNm": 8 if bike else 30,
                "ckpMaxRpm": 15000 if bike else 8000,
                "wheelRadiusM": 0.31,
                "finalDrive": 4.7 if bike else 3.2,
                "reverseRatio": 0 if bike else 3.40,
                "ratios": [2.73, 1.94, 1.55, 1.30, 1.13, 0.96] if bike else [4.17, 2.34, 1.52, 1.14, 0.87, 0.69]}
    p = defaults | values
    require(p["startFuelL"] <= p["tankL"] and p["lowFuelL"] < p["tankL"]
            and p["idleRpm"] < p["redlineRpm"] and p["peakTorqueRpm"] < p["redlineRpm"]
            and p["ckpMaxRpm"] >= p["redlineRpm"] + REV_LIMITER_OVERSHOOT_RPM
            and p["idleRpm"] < p["idleHoldRpm"] < p["fuelCutRpm"], "Inconsistent fuel or engine limits")
    # Wide open at the rev limiter (VehicleParameters.h maxEngineAirGps).
    max_air = (p["redlineRpm"] + REV_LIMITER_OVERSHOOT_RPM) / 120 * p["displacementL"] * 1.2 * 0.85 * (0.16 + 0.84)
    require(max_air <= MAX_PROFILE_AIR_GPS, "Displacement and redline exceed the MAF sensor's air flow range")
    require(max_geared_speed_kph(p) <= MAX_PROFILE_SPEED_KPH,
            "The tallest gear (forward or reverse) at the rev limiter exceeds the speed the wheel sensors can report")
    require(max_fuel_rate_lph(p) <= MAX_PROFILE_FUEL_LPH, "Engine speed and torque exceed the fuel rate CAN can report")
    if "modelRotationDeg" in profile:
        entry = profile["modelRotationDeg"]
        require(record(entry), "Invalid model rotation evidence")
        value = entry.get("value")
        require(isinstance(value, list) and len(value) == 3
                and all(number(v) and abs(v) <= 360 for v in value), "Invalid model rotation")
    require(len(profile["markers"]) <= 128, "At most 128 markers are supported")
    for key, entry in profile["markers"].items():
        require(bool(IDENTIFIER.fullmatch(key)) and record(entry), f"Invalid marker: {key}")
        value = entry.get("value")
        require(isinstance(value, list) and len(value) == 3
                and all(number(v) and abs(v) <= 20 for v in value), f"Invalid marker coordinates: {key}")
    if "electrical" in profile:
        require(version == 2 and simulation == "automatic-car",
                "Electrical circuits require profile version 2 and an automatic car")
        validate_electrical(profile["electrical"], record)
        # A wired MAF replaces the engine-sized one; its characteristic must cover the engine.
        maf = profile["electrical"].get("sensors", {}).get("maf", {}).get("curve")
        require(not maf or maf[-1][0] >= max_air, "The wired MAF characteristic ends below the engine's maximum air flow")


SENSORS = ("ect", "ect2", "iat", "map", "maf", "tps", "tps_b", "app_a", "app_b", "ckp", "cmp_a", "cmp_b", "ks")
SIGNALS = ("eld", "alt_l", "alt_f", "alt_c", "oil_pressure", "etcs_power", "af_heater", "ho2s_heater")
CONSUMERS = ("ECM", "TCM", "starter", "fuel_pump", "alternator", "throttle_actuator", "throttle_drive", "throttle_return",
             "af_heater", "ho2s_heater", "ignition_coil_1", "ignition_coil_2", "ignition_coil_3", "ignition_coil_4",
             "low_beam_left", "low_beam_right", "high_beam_left", "high_beam_right",
             "parking", "parking_right", "parking_rear")
SOURCE_CONSUMERS = ("alternator", "throttle_drive")
CONTROLS = ("always", "ignition", "start", "park_neutral", "pump", "alternator", "parking", "low_beam", "high_beam",
            "oil_pressure_low", "etcs_relay", "throttle_drive", "af_heater", "ho2s_heater", "ignition_coils")
IGNITION_COILS = {f"ignition_coil_{cylinder}" for cylinder in range(1, 5)}
MAX_NODES, MAX_BRANCHES = 160, 256


def curve(points):
    """2-16 [physical, volts] points: physical rising, volts within 0-5 V and strictly monotonic."""
    if not isinstance(points, list) or not 2 <= len(points) <= 16:
        return False
    direction = 0
    for i, p in enumerate(points):
        if not (isinstance(p, list) and len(p) == 2 and number(p[0]) and -100 <= p[0] <= 10000
                and number(p[1]) and 0 <= p[1] <= 5):
            return False
        if i == 0:
            continue
        dv = p[1] - points[i - 1][1]
        if p[0] <= points[i - 1][0] or dv == 0 or (direction and (dv > 0) != (direction > 0)):
            return False
        direction = 1 if dv > 0 else -1
    return True


def validate_electrical(circuit, evidence):
    def require(condition, message):
        if not condition:
            raise ValueError(message)

    def label(v):
        return isinstance(v, str) and bool(v.strip()) and len(v) <= 200 and all(ord(c) >= 32 for c in v)

    def bounded(v, low, high):
        return number(v) and low <= v <= high

    def node_pair(v, extra=()):
        allowed = {"positive", "negative", *extra}
        return (isinstance(v, dict) and set(v) == allowed and isinstance(v["positive"], str) and v["positive"] in nodes
                and isinstance(v["negative"], str) and v["negative"] in nodes and v["positive"] != v["negative"])

    identifier = re.compile(r"[a-z][a-z0-9_]{0,63}\Z")
    required = {"nodes", "branches", "consumers", "primeMs", "evidence"}
    require(isinstance(circuit, dict) and required <= set(circuit) <= required | {"shortReturn", "battery", "signals", "sensors", "dtcs"},
            "Invalid circuit sections")
    require(bounded(circuit["primeMs"], 0, 10000) and int(circuit["primeMs"]) == circuit["primeMs"]
            and evidence(circuit["evidence"]), "Invalid circuit timing/evidence")
    nodes, branches, consumers = circuit["nodes"], circuit["branches"], circuit["consumers"]
    require(isinstance(nodes, dict) and 2 <= len(nodes) <= MAX_NODES and {"battery", "ground"} <= set(nodes)
            and all(identifier.fullmatch(k) and label(v) for k, v in nodes.items()), "Invalid circuit nodes")
    short_return = circuit.get("shortReturn", "ground")
    require(isinstance(short_return, str) and short_return in nodes and short_return != "battery",
            "Invalid circuit short return")
    if "battery" in circuit:
        battery = circuit["battery"]
        require(isinstance(battery, dict) and set(battery) == {"ohms", "capacityAh", "initialSoc", "evidence"}
                and bounded(battery["ohms"], .001, 1) and bounded(battery["capacityAh"], 1, 300)
                and bounded(battery["initialSoc"], .05, 1) and evidence(battery["evidence"]), "Invalid battery model")
    if "signals" in circuit:
        signals = circuit["signals"]
        require(isinstance(signals, dict) and bool(signals)
                and set(signals) <= set(SIGNALS)
                and all(node_pair(v) for v in signals.values()), "Invalid circuit signals")
    dtcs = circuit.get("dtcs", {})
    if "dtcs" in circuit:
        require(isinstance(dtcs, dict) and bool(dtcs), "Invalid circuit DTCs")
        codes = set()
        for monitor, d in dtcs.items():
            require(monitor in DTC_RULES["monitors"] and isinstance(d, dict) and set(d) == {"code", "title", "evidence"}
                    and label(d["title"]) and evidence(d["evidence"]), f"Invalid circuit DTC: {monitor}")
            require(isinstance(d["code"], str) and bool(DTC_CODE.match(d["code"]))
                    and d["code"] not in DTC_RULES["reserved"] and d["code"] not in codes,
                    f"DTC codes must be unique manufacturer-controlled codes the application does not use: {monitor}")
            codes.add(d["code"])
    for monitor, signal in sorted(DTC_RULES["monitors"].items()):
        require(signal not in circuit.get("signals", {}) or monitor in dtcs,
                f"The {signal} signal needs a code for the {monitor} monitor in dtcs")
    # Sensor inputs: the engine controller terminal pair each sensor is read at, and an optional characteristic.
    sensors = circuit.get("sensors", {})
    if "sensors" in circuit:
        require(isinstance(sensors, dict) and bool(sensors), "Invalid circuit sensors")
        for name, s in sensors.items():
            require(name in SENSORS and isinstance(s, dict)
                    and {"positive", "negative", "evidence"} <= set(s)
                    <= {"positive", "negative", "curve", "lowV", "highV", "evidence"}
                    and all(k not in s or (number(s[k]) and 0 <= s[k] <= 5) for k in ("lowV", "highV"))
                    and s.get("lowV", DEFAULT_SENSOR_LOW_V) < s.get("highV", DEFAULT_SENSOR_HIGH_V)
                    and isinstance(s["positive"], str) and s["positive"] in nodes
                    and isinstance(s["negative"], str) and s["negative"] in nodes and s["positive"] != s["negative"]
                    and evidence(s["evidence"]) and ("curve" not in s or curve(s["curve"])),
                    "Invalid circuit sensor")
    require(isinstance(branches, list) and 1 <= len(branches) <= MAX_BRANCHES, "Invalid circuit branches")
    kinds = {}
    sensor_elements = {}
    for b in branches:
        require(isinstance(b, dict) and {"id", "name", "from", "to", "kind", "ohms", "evidence"} <= set(b)
                and set(b) <= {"id", "name", "from", "to", "kind", "ohms", "volts", "evidence", "control", "coil", "pullInA",
                               "ratingA", "normallyClosed", "lowVolts", "lowSense", "track", "maxA", "rectifier",
                               "sensor", "powerSupply"},
                "Invalid circuit branch fields")
        require(isinstance(b["id"], str) and identifier.fullmatch(b["id"]) and b["id"].startswith("el_")
                and b["id"] not in kinds and label(b["name"])
                and isinstance(b["from"], str) and b["from"] in nodes and isinstance(b["to"], str)
                and b["to"] in nodes and b["from"] != b["to"]
                and b["kind"] in ("wire", "switch", "fuse", "relay", "load", "source")
                and bounded(b["ohms"], .001, 1e6) and evidence(b["evidence"]), "Invalid circuit branch")
        # A source may be gated by a coil (an alternator field input); a relay must be.
        gated = "coil" in b or "pullInA" in b
        low = "lowVolts" in b or "lowSense" in b
        track = b.get("track")
        require((b.get("control") in CONTROLS if b["kind"] in ("switch", "source") else "control" not in b)
                and (bounded(b.get("ratingA"), .1, 500) if b["kind"] == "fuse" else "ratingA" not in b)
                and (bounded(b.get("volts"), .1, 60) if b["kind"] == "source" else "volts" not in b)
                and (isinstance(b.get("coil"), str) and bounded(b.get("pullInA"), .001, 20)
                     if b["kind"] == "relay" or (b["kind"] == "source" and gated) else not gated)
                and (isinstance(b.get("normallyClosed", False), bool) if b["kind"] == "relay" else "normallyClosed" not in b)
                and ((bounded(b.get("lowVolts"), .1, 60) and node_pair(b.get("lowSense"), ("belowV",))
                      and bounded(b["lowSense"]["belowV"], 0, 60)) if b["kind"] == "source" and low else not low)
                and ("maxA" not in b or (b["kind"] == "source" and bounded(b["maxA"], .001, 2000)))
                and ("rectifier" not in b or (b["kind"] == "source" and isinstance(b["rectifier"], bool)))
                and ("track" not in b or (b["kind"] == "source" and isinstance(track, dict)
                                          and set(track) == {"branch", "fullScaleA", "atZeroV", "atFullV"}
                                          and isinstance(track["branch"], str) and bounded(track["fullScaleA"], .1, 1000)
                                          and bounded(track["atZeroV"], 0, 60) and bounded(track["atFullV"], 0, 60))),
                "Invalid control or rating")
        require(b.get("control") not in ("etcs_relay", "throttle_drive") or "etcs_power" in circuit.get("signals", {}),
                "ETCS controls require the etcs_power signal")
        require("powerSupply" not in b or (b["kind"] == "source" and node_pair(b["powerSupply"])),
                "Invalid source power supply")
        if "sensor" in b:
            # A thermistor or potentiometer half is a load; an active sensor output is a source.
            s = b["sensor"]
            role = s.get("role") if isinstance(s, dict) else None
            require(isinstance(s, dict) and {"id", "role"} <= set(s) <= {"id", "role", "pullup"}
                    and isinstance(s["id"], str) and s["id"] in sensors
                    and (role in ("thermistor", "upper", "lower") if b["kind"] == "load"
                         else b["kind"] == "source" and role == "output")
                    and (isinstance(s.get("pullup"), str) if role == "thermistor" else "pullup" not in s)
                    and not (b["kind"] == "source" and ("track" in b or "lowVolts" in b)),
                    "Invalid circuit sensor element")
            elements = sensor_elements.setdefault(s["id"], {})
            require(role not in ("upper", "lower") or role not in elements,
                    "Duplicate potentiometer half")
            elements[role] = b
        kinds[b["id"]] = b["kind"]
    for b in branches:
        # A relay coil may be a load (pickup current) or a source (follows its active state).
        require("coil" not in b or kinds.get(b["coil"]) == "load"
                or (b["kind"] == "relay" and kinds.get(b["coil"]) == "source"), "Unknown relay or source coil")
        require("track" not in b or b["track"]["branch"] in kinds, "Unknown tracked branch")
        require("pullup" not in b.get("sensor", {}) or kinds.get(b["sensor"]["pullup"]) == "load",
                "Thermistor pull-up must be a load")
    for name in sensors:
        elements = sensor_elements.get(name, {})
        require(elements, "Circuit sensor has no element")
        upper, lower = elements.get("upper"), elements.get("lower")
        if upper or lower:
            require(upper and lower and upper["ohms"] == lower["ohms"] and upper["to"] == lower["from"],
                    "Potentiometer needs matched upper and lower halves sharing a wiper")
    require(isinstance(consumers, dict) and bool(consumers)
            and set(consumers) <= set(CONSUMERS), "Invalid circuit consumers")
    signals = circuit.get("signals", {})
    require("etcs_power" not in signals or {"throttle_drive", "throttle_actuator"} <= consumers.keys(),
            "The etcs_power signal requires throttle_drive and throttle_actuator consumers")
    for heater in ("af_heater", "ho2s_heater"):
        require(heater not in signals or heater in consumers, "Heater signals require the matching consumers")
    # Ignition coils are monitored per cylinder: all four are wired, with a driver, or none.
    coil_driver = any(b.get("control") == "ignition_coils" for b in branches)
    require(IGNITION_COILS & consumers.keys() == (IGNITION_COILS if coil_driver else set()),
            "Ignition coils need four consumers and an ignition_coils driver")
    for name, c in consumers.items():
        # The alternator and throttle drive bindings observe a source's output; the others a load.
        load_kind = "source" if name in SOURCE_CONSUMERS else "load"
        require(isinstance(c, dict) and set(c) == {"positive", "negative", "minimumV", "load", "minimumA"}
                and isinstance(c["positive"], str) and c["positive"] in nodes
                and isinstance(c["negative"], str) and c["negative"] in nodes and c["positive"] != c["negative"]
                and bounded(c["minimumV"], .1, 16) and bounded(c["minimumA"], .001, 500)
                and isinstance(c["load"], str) and kinds.get(c["load"]) == load_kind, "Invalid circuit consumer")
        load = next(b for b in branches if b["id"] == c["load"])
        require(load["from"] == c["positive"] and load["to"] == c["negative"], "Consumer/load terminals differ")
