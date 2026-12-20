"""Validate data-only vehicle profiles. Bounds are shared with the C++ loader."""
import json
import math
from pathlib import Path
import re

RULES = json.loads((Path(__file__).resolve().parents[1] /
                   "resources/vehicle-profiles/parameter-rules.json").read_text(encoding="utf-8"))
IDENTIFIER = re.compile(r"[a-z0-9][a-z0-9_-]{0,63}\Z")
# Shared with src/core/vehicle/VehicleParameters.h (kRevLimiterOvershootRpm, kMaxProfileAirGps).
REV_LIMITER_OVERSHOOT_RPM = 200
MAX_PROFILE_AIR_GPS = 500
# kMaxProfileSpeedKph and kMaxProfileFuelLph: within the 400 km/h wheel speed sensors and CAN FuelRate.
MAX_PROFILE_SPEED_KPH = 380
MAX_PROFILE_FUEL_LPH = 640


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
    require(number(version) and version == 1
            and profile.get("simulation") == simulation and text(profile.get("summary")),
            "Invalid profile version, simulation or summary")
    require(set(profile) <= {"profileVersion", "simulation", "summary", "sources", "parameters", "markers", "modelRotationDeg"},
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
        return isinstance(entry, dict) and set(entry) <= {"value", "status", "source", "locator", "note"} \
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
