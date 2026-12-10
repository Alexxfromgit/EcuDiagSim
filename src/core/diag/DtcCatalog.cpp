#include "diag/DtcCatalog.h"

namespace ecusim {

const QList<DtcCatalogEntry> &dtcCatalog()
{
    using namespace dtc;
    static const QList<DtcCatalogEntry> catalog = {
        {P1601, "ECM", "Side stand switch circuit (simulator code)",
            "Motorcycle: switch input outside 0.2..4.8 V for 0.2 s. Simulator-defined code, not a manufacturer's."},
        {P1602, "ECM", "Clutch lever switch circuit (simulator code)",
            "Motorcycle: switch input outside 0.2..4.8 V for 0.2 s. Simulator-defined code, not a manufacturer's."},
        {P1603, "ECM", "Engine stop switch circuit (simulator code)",
            "Motorcycle: switch input outside 0.2..4.8 V for 0.2 s. Simulator-defined code, not a manufacturer's."},
        {P1604, "ECM", "Tip-over sensor circuit (simulator code)",
            "Motorcycle: sensor input outside 0.2..4.8 V for 0.2 s. Simulator-defined code, not a manufacturer's."},
        {P0116, "ECM", "Engine coolant temperature sensor range/performance",
            "Signal jumps more than 10 degC within 100 ms, or does not move during warm-up. Two trips."},
        {P0117, "ECM", "Engine coolant temperature sensor circuit low",
            "For generic sensors, voltage below 0.2 V (short to ground, reads very hot) for 0.5 s. The Honda CU2 triggers at 0.08 V or less."},
        {P0118, "ECM", "Engine coolant temperature sensor circuit high",
            "For generic sensors, voltage above 4.8 V (open circuit or short to battery, reads -40 degC) for 0.5 s. The Honda CU2 triggers at 4.90 V or more."},
        {P0121, "ECM", "Throttle position sensor range/performance",
            "Measured throttle angle deviates more than 20 % from the commanded angle for 0.5 s. Two trips."},
        {P0122, "ECM", "Throttle position sensor circuit low",
            "For generic sensors, voltage below 0.2 V (open circuit or short to ground) for 0.2 s. The Honda CU2 triggers at 0.3 V or less."},
        {P0123, "ECM", "Throttle position sensor circuit high",
            "For generic sensors, voltage above 4.8 V (short to battery) for 0.2 s. The Honda CU2 triggers at 4.8 V or more."},
        {P0217, "ECM", "Engine over temperature", "Coolant temperature above 118 degC for 3 s."},
        {P0335, "ECM", "Crankshaft position sensor circuit",
            "No engine speed signal while cranking or while the engine was running."},
        {P0562, "ECM", "System voltage low", "Supply voltage below 11.0 V with the engine running for 3 s."},
        {P0107, "ECM", "Manifold absolute pressure sensor circuit low",
            "Honda PCM input C11 at 0.23 V or less (about 3 kPa) for 2 s: VCC1 supply lost, signal open or shorted to ground. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P0108, "ECM", "Manifold absolute pressure sensor circuit high",
            "Honda PCM input C11 at 4.49 V or more (about 160 kPa) for 2 s: SG1 return open. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P0112, "ECM", "Intake air temperature sensor circuit low",
            "Honda PCM input B32 at 0.08 V or less (about 180 degC) for 2 s: signal shorted to ground. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P0113, "ECM", "Intake air temperature sensor circuit high",
            "Honda PCM input B32 at 4.90 V or more (about -40 degC) for 2 s: sensor, signal or SG2 return open. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P0222, "ECM", "Throttle position sensor B circuit low",
            "Honda PCM input C21 at 0.3 V or less for 0.2 s: VCC3 supply lost, signal open or shorted to ground. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P0223, "ECM", "Throttle position sensor B circuit high",
            "Honda PCM input C21 at 4.8 V or more for 0.2 s: SG3 return open. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P2135, "ECM", "Throttle position sensor A/B voltage correlation",
            "Both tracks in range but more than 10 % apart for 0.5 s. Code per the repair manual; "
            "the tolerance and debounce are simulator estimates."},
        {P2122, "ECM", "Accelerator pedal position sensor A circuit low",
            "Honda PCM input A18 at 0.2 V or less for 0.2 s: VCC4 supply lost, signal open or shorted to ground. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P2123, "ECM", "Accelerator pedal position sensor A circuit high",
            "Honda PCM input A18 at 4.9 V or more for 0.2 s: SG4 return open. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P2127, "ECM", "Accelerator pedal position sensor B circuit low",
            "Honda PCM input A19 at 0.2 V or less for 0.2 s: VCC5 supply lost, signal open or shorted to ground. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P2128, "ECM", "Accelerator pedal position sensor B circuit high",
            "Honda PCM input A19 at 4.0 V or more for 0.2 s: SG5 return open. Thresholds are the readings the Honda service manual troubleshoots from; "
            "the debounce is a simulator estimate."},
        {P2184, "ECM", "Engine coolant temperature sensor 2 circuit low",
            "Honda PCM input A34 at 0.08 V or less (about 180 degC) for 2 s: signal shorted to ground. Thresholds "
            "are the readings the Honda service manual troubleshoots from; the debounce is a simulator estimate."},
        {P2185, "ECM", "Engine coolant temperature sensor 2 circuit high",
            "Honda PCM input A34 at 4.90 V or more (about -40 degC) for 2 s: sensor, signal or SG6 return open. "
            "Thresholds are the readings the Honda service manual troubleshoots from; the debounce is a simulator estimate."},
        {P0340, "ECM", "Camshaft position sensor A no signal",
            "Honda PCM input C45 without pulses for 0.1 s while the crankshaft turns: sensor supply (fuse No. 7), "
            "ground or signal open, or the signal shorted. Code per the Honda service manual; the debounce is a "
            "simulator estimate."},
        {P0365, "ECM", "Camshaft position sensor B no signal",
            "Honda PCM input C31 without pulses for 0.1 s while the crankshaft turns: sensor supply (PGM-FI main "
            "relay 1), ground or signal open, or the signal shorted. Code per the Honda service manual; the debounce "
            "is a simulator estimate."},
        {P0325, "ECM", "Knock sensor circuit",
            "Honda PCM input C46 without a signal for 5 s at 3,000 rpm or more (the speed the service manual "
            "troubleshoots at): signal open or shorted to ground. The debounce is a simulator estimate."},
        {P1658, "ECM", "ETCS control relay ON malfunction",
            "Honda PCM input C1 (IG1ETCS) live during the key-on check with the ETCS control relay released: relay "
            "stuck, A21 shorted to ground or C1 shorted to power. Code per the Honda service manual; the check "
            "window and threshold are simulator estimates."},
        {P1659, "ECM", "ETCS control relay OFF malfunction",
            "Honda PCM input C1 (IG1ETCS) below 6 V for 0.5 s with the relay energised: fuse No. 18 DBW, the relay, "
            "or the A21/C1 wiring. The electronic throttle shuts down for the drive cycle. Threshold and debounce "
            "are simulator estimates."},
        {P2101, "ECM", "Electronic throttle control system (ETCS) malfunction",
            "No throttle actuator current for 0.5 s with IG1ETCS live: actuator or C3/C4 wiring open. The "
            "electronic throttle shuts down; the plate rests at its default position. Threshold and debounce are "
            "simulator estimates."},
        {P2118, "ECM", "Throttle actuator current range/performance",
            "Throttle actuator current above 4 A for 0.2 s (a short in the C3/C4 actuator wiring), typically once "
            "the pedal is pressed. The electronic throttle shuts down. Threshold and debounce are simulator estimates."},
        {P0135, "ECM", "A/F sensor (sensor 1) heater circuit",
            "Honda heater driver C9: no heater current while switched on, or no battery voltage at C9 while off, for "
            "2 s. Fuse No. 14, the PGM-FI subrelay, the heater or its wiring. Thresholds and debounce are simulator "
            "estimates."},
        {P0141, "ECM", "Secondary HO2S (sensor 2) heater circuit",
            "Honda heater driver B4: no heater current while switched on, or no battery voltage at B4 while off, for "
            "2 s. Fuse No. 7 ACG, the heater or its wiring. Thresholds and debounce are simulator estimates."},
        {P2138, "ECM", "Accelerator pedal position sensor A/B voltage correlation",
            "Both tracks in range but more than 10 % apart for 0.5 s. Code per the repair manual; "
            "the tolerance and debounce are simulator estimates."},
        {P1297, "ECM", "Electrical load detector (ELD) circuit low voltage",
            "Honda PCM input A24 below 0.08 V for 3 s with the PCM powered (ELD output short to ground). "
            "Code and causes per the repair manual; the threshold and debounce are simulator estimates."},
        {P1298, "ECM", "Electrical load detector (ELD) circuit high voltage",
            "Honda PCM input A24 above 4.92 V for 3 s with the PCM powered (ELD supply, ground or output open). "
            "Code and causes per the repair manual; the threshold and debounce are simulator estimates."},
        {P0700, "ECM", "Transmission control system (MIL request)",
            "The TCM requests the malfunction indicator lamp over CAN."},
        {P0101, "ECM", "Mass air flow sensor range/performance",
            "Measured air flow deviates more than 30 % from the speed-density model for 5 s, engine warm. Two trips."},
        {P0102, "ECM", "Mass air flow sensor circuit low", "For generic sensors, voltage below 0.2 V for 1 s. The Honda CU2 triggers at 0.1 V or less."},
        {P0103, "ECM", "Mass air flow sensor circuit high", "For generic sensors, voltage above 4.8 V for 1 s. The Honda CU2 triggers at 4.89 V or more."},
        {P0131, "ECM", "O2 sensor circuit low voltage (bank 1 sensor 1)",
            "Below 0.04 V for 5 s with the engine warm and running (a working cell stays above 0.08 V)."},
        {P0132, "ECM", "O2 sensor circuit high voltage (bank 1 sensor 1)", "Above 1.2 V for 2 s."},
        {P0134, "ECM", "O2 sensor circuit no activity detected (bank 1 sensor 1)",
            "The signal stays between 0.3 and 0.6 V for a 10 s window in which it should switch."},
        {P0171, "ECM", "System too lean (bank 1)",
            "Short + long term fuel trim above +23 % for 5 s in closed loop. Two trips."},
        {P0172, "ECM", "System too rich (bank 1)",
            "Short + long term fuel trim below -23 % for 5 s in closed loop. Two trips."},
        {P0300, "ECM", "Random/multiple cylinder misfire detected",
            "Misfires on more than one cylinder in a 200-revolution window."},
        {misfireDtc(1), "ECM", "Cylinder 1 misfire detected", "More than 5 % misfires of the cylinder in 200 revolutions."},
        {misfireDtc(2), "ECM", "Cylinder 2 misfire detected", "More than 5 % misfires of the cylinder in 200 revolutions."},
        {misfireDtc(3), "ECM", "Cylinder 3 misfire detected", "More than 5 % misfires of the cylinder in 200 revolutions."},
        {misfireDtc(4), "ECM", "Cylinder 4 misfire detected", "More than 5 % misfires of the cylinder in 200 revolutions."},
        {P0462, "ECM", "Fuel level sensor circuit low",
            "Sender voltage below 0.2 V (short to ground, reads full) for 2 s."},
        {P0463, "ECM", "Fuel level sensor circuit high",
            "Sender voltage above 4.8 V (open circuit, reads empty) for 2 s."},
        {P0522, "ECM", "Engine oil pressure sensor circuit low",
            "Sensor voltage below 0.2 V (open circuit or short to ground) for 2 s."},
        {P0523, "ECM", "Engine oil pressure sensor circuit high", "Sensor voltage above 4.8 V for 2 s."},
        {P0524, "ECM", "Engine oil pressure too low",
            "Below 0.4 bar with the engine running for more than 3 s, for 2 s."},
        {P0914, "ECM", "Gear shift position circuit",
            "Manual gearbox: gear position sensor voltage outside 0.2..4.8 V for 0.2 s. The gear is unknown: "
            "not counted as neutral, reported as invalid on CAN."},
        {P2176, "ECM", "Throttle actuator control system - idle position not learned",
            "A new throttle body has not been adapted yet. Run routine 0x0201 (throttle adaptation)."},
        {P0218, "TCM", "Transmission fluid over temperature", "Fluid temperature above 135 degC for 3 s."},
        {P0500, "TCM", "Vehicle speed signal", "Vehicle speed from the ABS is missing or flagged invalid for 0.5 s."},
        {P0711, "TCM", "Transmission fluid temperature sensor range/performance",
            "Signal jumps more than 10 degC within 100 ms. Two trips."},
        {P0712, "TCM", "Transmission fluid temperature sensor circuit low", "Sensor voltage below 0.2 V for 0.5 s."},
        {P0713, "TCM", "Transmission fluid temperature sensor circuit high", "Sensor voltage above 4.8 V for 0.5 s."},
    };
    static const QList<DtcCatalogEntry> full = [] {
        QList<DtcCatalogEntry> list = catalog;
        static const char *kWheelText[4] = {"Left front wheel speed sensor", "Right front wheel speed sensor",
            "Left rear wheel speed sensor", "Right rear wheel speed sensor"};
        for (int i = 0; i < 4; ++i) {
            list.append({wheel(i, FtbShortGround), "ABS", kWheelText[i], "Sensor line shorted to ground for 0.2 s."});
            list.append({wheel(i, FtbShortBattery), "ABS", kWheelText[i], "Sensor line shorted to battery for 0.2 s."});
            list.append({wheel(i, FtbOpen), "ABS", kWheelText[i], "Sensor circuit open for 0.2 s."});
            list.append({wheel(i, FtbSignalInvalid), "ABS", kWheelText[i],
                "Speed deviates more than 25 % from the median of the other wheels and from the other wheel on its side "
                "(cornering) above 10 km/h for 0.5 s."});
        }
        list.append({C0460Low, "ABS", "Steering angle sensor circuit low", "Sensor voltage below 0.2 V for 0.2 s."});
        list.append({C0460Calibration, "ABS", "Steering angle sensor missing calibration",
            "No zero point learned (new module or sensor). Run routine 0x0401 with the wheels straight."});
        list.append({C0460Plausibility, "ABS", "Steering angle sensor signal plausibility failure",
            "Above 30 km/h with no yaw for 3 s the steering angle reads more than 8 deg (e.g. after a wheel alignment)."});
        list.append({C0196Low, "ABS", "Yaw rate sensor circuit low", "Sensor voltage below 0.2 V for 0.2 s."});
        list.append({C0196High, "ABS", "Yaw rate sensor circuit high", "Sensor voltage above 4.8 V for 0.2 s."});
        for (int i = 0; i < 2; ++i) {
            const char *text = i == 0 ? "Driver frontal stage 1 deployment control" : "Passenger frontal stage 1 deployment control";
            list.append({squib(i, FtbResistanceLow), "SRS", text, "Squib circuit below 1.0 ohm for 2 s (short between the leads)."});
            list.append({squib(i, FtbResistanceHigh), "SRS", text,
                "Squib circuit above 4.0 ohm for 2 s (open: connector, clock spring, or a fired airbag)."});
        }
        list.append({B0050BeltSwitch, "SRS", "Driver seat belt buckle switch circuit open",
            "Neither the buckled nor the unbuckled resistance: the circuit is open, for 2 s."});
        list.append({B0052Deployment, "SRS", "Deployment commanded",
            "The airbags were fired. Stored with the crash record; cannot be cleared - the module must be replaced."});
        static const char *kTpmsText[4] = {"Left front tire pressure sensor", "Right front tire pressure sensor",
            "Left rear tire pressure sensor", "Right rear tire pressure sensor"};
        for (int i = 0; i < 4; ++i)
            list.append({tpmsSensor(i), "BCM", kTpmsText[i],
                "No radio message with the learned sensor ID for 10 s with the ignition on (flat battery, "
                "or a new sensor whose ID has not been learned)."});
        list.append({B1318, "BCM", "Battery voltage low", "Supply voltage below 11.0 V with ignition on for 3 s."});
        list.append({B1601, "BCM", "Left low beam circuit",
            "No lamp current although the low beam output is switched on (bulb or wiring open)."});
        list.append({U0100, "TCM, ABS, BCM", "Lost communication with ECM", "ECM messages missing on the bus."});
        list.append({U0101, "ECM, BCM", "Lost communication with TCM", "TCM messages missing on the bus."});
        list.append({U0121, "ECM, TCM, BCM", "Lost communication with ABS control module",
            "ABS messages missing on the bus."});
        list.append({U0140, "ECM, ABS", "Lost communication with body control module",
            "BCM messages missing on the bus."});
        list.append({U0415Counter, "ECM", "Invalid data received from ABS control module",
            "Alive counter of ABS_WheelSpeeds does not change for 10 frames."});
        list.append({U0415Checksum, "ECM", "Invalid data received from ABS control module",
            "Checksum of ABS_WheelSpeeds wrong for 10 frames."});
        list.append({U3000NotConfigured, "ABS, BCM, SRS", "Control module not configured",
            "Variant coding (DID 0x0100) is blank, e.g. after the module was replaced. Write it with 0x2E."});
        return list;
    }();
    return full;
}

QString dtcDescription(quint32 code)
{
    for (const DtcCatalogEntry &e : dtcCatalog())
        if (e.code == code)
            return QString::fromLatin1(e.text);
    for (const DtcCatalogEntry &e : dtcCatalog())
        if ((e.code >> 8) == (code >> 8))
            return QString::fromLatin1(e.text);
    return {};
}

QString dtcDescription(quint32 code, VehicleKind kind)
{
    if (kind == VehicleKind::Motorcycle) {
        using namespace dtc;
        for (int i : {0, 2})
            for (quint8 ftb : {FtbShortGround, FtbShortBattery, FtbOpen, FtbSignalInvalid})
                if ((code >> 8) == (wheel(i, ftb) >> 8))
                    return i == 0 ? QStringLiteral("Front wheel speed sensor") : QStringLiteral("Rear wheel speed sensor");
    }
    return dtcDescription(code);
}

} // namespace ecusim
