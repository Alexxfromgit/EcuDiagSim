#pragma once

namespace ecusim {

/// Lumped 12 V lead-acid battery: open-circuit voltage from state of charge plus a polarization
/// voltage that lags the current. Charge acceptance falls as the battery fills, so a regulated
/// alternator holds the terminal near its set-point instead of pushing a constant current.
/// The constants are training estimates, not a fitted battery's datasheet.
class LeadAcidBattery
{
public:
    LeadAcidBattery(double capacityAh = 60.0, double initialSoc = 0.85);
    /// Resting EMF for the current state of charge: about 11.8 V empty, 12.7 V full.
    double openCircuitV() const { return 11.8 + 0.9 * m_soc; }
    /// EMF seen through the internal resistance: rest voltage plus polarization.
    double emf() const { return openCircuitV() + m_polarization; }
    double soc() const { return m_soc; }
    bool depleted() const { return m_soc == 0.0; }
    double polarizationV() const { return m_polarization; }
    /// dischargeA is the current leaving the positive post (negative while charging).
    void step(double dt, double dischargeA);
    void reset() { m_soc = m_initialSoc; m_polarization = 0.0; }

private:
    double m_capacityAh, m_initialSoc, m_soc, m_polarization = 0.0;
};

} // namespace ecusim
