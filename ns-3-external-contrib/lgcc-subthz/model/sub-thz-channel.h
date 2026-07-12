// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * sub-thz-channel.h
 *
 * Sub-THz Channel Model for ns-3
 * 3GPP TR 38.901-compliant with molecular absorption and two-state Markov blockage.
 *
 * Part of: "Predictive Carrying Capacity: Adapting Biology-Inspired
 *           Multi-Hop Congestion Control for 6G Sub-THz Networks"
 */

#ifndef SUB_THZ_CHANNEL_H
#define SUB_THZ_CHANNEL_H

#include "ns3/channel.h"
#include "ns3/event-id.h"
#include "ns3/log.h"
#include "ns3/net-device.h"
#include "ns3/nstime.h"
#include "ns3/object.h"
#include "ns3/ptr.h"
#include "ns3/random-variable-stream.h"
#include "ns3/simulator.h"
#include "ns3/traced-callback.h"

#include <cmath>
#include <vector>

namespace ns3
{

// ============================================================
//  Physical Constants
// ============================================================
constexpr double SPEED_OF_LIGHT_MPS = 3.0e8;
constexpr double BOLTZMANN_CONST = 1.38e-23; // J/K
constexpr double NOISE_TEMPERATURE = 290.0;  // K

// ============================================================
//  Link State Enumeration
// ============================================================
enum class SubThzLinkState : uint8_t
{
    LOS = 0,
    BLOCKED = 1
};

// ============================================================
//  Sub-THz Channel Parameters (Table I from paper)
// ============================================================
struct SubThzChannelParams
{
    double freqGhz;        // Carrier frequency in GHz (140 or 220)
    double bandwidthGhz;   // Channel bandwidth in GHz
    double txPowerDbm;     // Transmit power in dBm
    double txGainDbi;      // Tx antenna gain in dBi
    double rxGainDbi;      // Rx antenna gain in dBi
    double distanceM;      // Link distance in meters
    double blockageLossDb; // Blockage attenuation in dB (30-40)
    double beamWidthDeg;   // 3dB beamwidth in degrees
    double humidityPct;    // Relative humidity in percent

    // Blockage Markov chain parameters
    double lambdaB; // Blockage arrival rate (events/s)
    double muB;     // Blockage recovery rate (events/s)

    // RIS parameters
    int risElements;      // Number of RIS elements (0 = no RIS)
    double risReconfigMs; // RIS reconfiguration latency in ms
    double risGainDb;     // Additional gain from RIS path

    // Deterministic blockage trace (for Scenario S1)
    bool deterministicBlockage = false;           // Use deterministic trace instead of Markov
    std::vector<double> blockageTimes;            // Start times (s) of blockage events
    double blockageDurationS = 0.010;             // Duration of each blockage (s)
    double blockageRampS = 0.00025;               // Linear ramp duration (s)
    double blockedRateFraction = 0.1;             // Fraction of LoS capacity during blockage

    static SubThzChannelParams Default140GHz()
    {
        return {140.0, 2.0, 20.0, 35.0, 35.0, 50.0, 35.0, 0.8, 50.0, 1.0, 5.0, 256, 0.5, 15.0,
                false, {}, 0.010, 0.00025, 0.1};
    }

    static SubThzChannelParams Default220GHz()
    {
        return {220.0, 5.0, 15.0, 38.0, 38.0, 30.0, 40.0, 0.5, 50.0, 2.0, 5.0, 256, 0.5, 12.0,
                false, {}, 0.010, 0.00025, 0.1};
    }
};

// ============================================================
//  Beam State: Cross-layer signals for predictor
// ============================================================
struct BeamState
{
    double rsrpNorm;         // Normalized RSRP [0,1]
    double angularOffsetDeg; // Angular offset in degrees
    double snrDerivative;    // dSNR/dt
    double rawRsrpDbm;       // Raw RSRP in dBm
    double snrDb;            // Current SNR in dB
};

// ============================================================
//  SubThzChannel: ns-3 Channel subclass
//
//  Models a point-to-point sub-THz link with:
//  - 3GPP-compliant path loss + molecular absorption
//  - Two-state Markov blockage (LoS/Blocked)
//  - Blockage precursor signatures (RSRP decay, angular jitter)
//  - RIS-assisted recovery with reconfiguration latency
// ============================================================
class SubThzChannel : public Channel
{
  public:
    static TypeId GetTypeId();

    SubThzChannel();
    ~SubThzChannel() override;

    // Channel interface
    std::size_t GetNDevices() const override;
    Ptr<NetDevice> GetDevice(std::size_t i) const override;

    // Attach exactly 2 devices (point-to-point)
    void Attach(Ptr<NetDevice> device);

    // Initialize channel with parameters
    void Initialize(const SubThzChannelParams& params, uint64_t seed);

    // ---- Channel State Queries ----
    SubThzLinkState GetLinkState() const;
    double GetCurrentSnrDb() const;
    double GetCurrentCapacityBps() const;
    double GetLosCapacityBps() const;
    bool IsRisActive() const;
    bool InPrecursorPhase() const;
    BeamState GetBeamState() const;

    // ---- Physical Layer Computations ----
    double ComputeFspl() const;
    double ComputeAbsorptionLoss() const;
    double ComputeSnr(bool blocked) const;
    double SpectralEfficiency(double snrDb) const;
    double ComputeCapacity(double snrDb) const;
    /** Advance channel state by one fluid-model time step (no Simulator needed) */
    void FluidStep(double t, double dt);
    // ---- Propagation delay ----
    Time GetDelay() const;
    void SetPropagationDelay(Time delay);

    // ---- Parameter access ----
    const SubThzChannelParams& GetParams() const;
    void SetLambdaB(double rate);
    void SetRisElements(int elements);

    // ---- Tracing ----
    TracedCallback<SubThzLinkState, double, double> m_stateChangeTrace;
    TracedCallback<double, double> m_capacityTrace;

  private:
    // Schedule next blockage transition (Markov chain)
    void ScheduleNextTransition();
    // Handle state transition event
    void DoTransition();
    // Periodic channel update (beam tracking)
    void PeriodicUpdate();
    // Activate RIS after reconfiguration delay
    void ActivateRis();

    SubThzChannelParams m_params;
    SubThzLinkState m_state;
    double m_timeInState;
    double m_currentSnrDb;
    double m_currentCapacityBps;
    double m_losCapacityBps;
    double m_prevSnrDb;

    // RIS state
    bool m_risActive;
    EventId m_risActivationEvent;

    // Beam tracking observables
    double m_rsrpDbm;
    double m_angularOffsetDeg;
    double m_snrDerivative;

    // Precursor injection
    Time m_precursorDuration;
    Time m_nextTransitionTime;
    bool m_inPrecursor;

    // Event scheduling
    EventId m_transitionEvent;
    EventId m_updateEvent;
    Time m_updateInterval;
    Time m_propagationDelay;

    // Fluid-mode state (used by FluidStep instead of ns-3 Simulator)
    bool m_fluidMode{false};
    double m_nextBlockageTime{0.0};
    double m_nextRecoveryTime{0.0};

    // Random variables
    Ptr<ExponentialRandomVariable> m_blockageInterarrival;
    Ptr<ExponentialRandomVariable> m_recoveryInterarrival;
    Ptr<UniformRandomVariable> m_precursorRv;
    Ptr<NormalRandomVariable> m_noiseRv;
    Ptr<NormalRandomVariable> m_rsrpNoiseRv;

    // Attached devices
    std::vector<Ptr<NetDevice>> m_devices;
};

} // namespace ns3

#endif // SUB_THZ_CHANNEL_H
