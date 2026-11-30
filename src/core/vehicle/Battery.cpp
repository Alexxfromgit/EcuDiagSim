#include "vehicle/Battery.h"

#include <algorithm>
#include <cmath>

namespace ecusim {

LeadAcidBattery::LeadAcidBattery(double capacityAh, double initialSoc)
    : m_capacityAh(std::max(1.0, capacityAh)), m_initialSoc(std::clamp(initialSoc, 0.0, 1.0)), m_soc(m_initialSoc)
{
}

void LeadAcidBattery::step(double dt, double dischargeA)
{
    if (!(dt > 0.0) || !std::isfinite(dischargeA)) return;
    m_soc = std::clamp(m_soc - dischargeA * dt / (m_capacityAh * 3600.0), 0.0, 1.0);
    // Polarization resistance: small while discharging; while charging it rises steeply with
    // state of charge (a nearly full battery accepts only a few amperes at 14 V).
    const double charging = dischargeA < 0.0;
    const double resistance = charging ? 0.01 + 0.4 * std::pow(m_soc, 8.0) : 0.004;
    const double target = -dischargeA * resistance;
    constexpr double kTauS = 2.5; // surface-charge settling, shortened for interactive training
    m_polarization += (target - m_polarization) * std::min(1.0, dt / kTauS);
}

} // namespace ecusim
