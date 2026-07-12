// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * sub-thz-channel.cc
 *
 * Sub-THz Channel Model implementation for ns-3.
 * (Force Build)
 */

#include "sub-thz-channel.h"

#include "ns3/double.h"
#include "ns3/integer.h"
#include "ns3/log.h"
#include "ns3/pointer.h"
#include "ns3/simulator.h"
#include "ns3/uinteger.h"

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("SubThzChannel");
NS_OBJECT_ENSURE_REGISTERED(SubThzChannel);

TypeId
SubThzChannel::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::SubThzChannel")
            .SetParent<Channel>()
            .SetGroupName("LgccSubthz")
            .AddConstructor<SubThzChannel>()
            .AddAttribute("UpdateInterval",
                          "Periodic channel update interval",
                          TimeValue(MicroSeconds(100)),
                          MakeTimeAccessor(&SubThzChannel::m_updateInterval),
                          MakeTimeChecker())
            .AddAttribute("PropagationDelay",
                          "Propagation delay of the sub-THz link",
                          TimeValue(MicroSeconds(100)),
                          MakeTimeAccessor(&SubThzChannel::m_propagationDelay),
                          MakeTimeChecker())
            .AddTraceSource("StateChange",
                            "Trace fired on link state change",
                            MakeTraceSourceAccessor(&SubThzChannel::m_stateChangeTrace),
                            "ns3::SubThzChannel::StateChangeTracedCallback")
            .AddTraceSource("Capacity",
                            "Trace fired on capacity update",
                            MakeTraceSourceAccessor(&SubThzChannel::m_capacityTrace),
                            "ns3::SubThzChannel::CapacityTracedCallback");
    return tid;
}

SubThzChannel::SubThzChannel()
    : m_state(SubThzLinkState::LOS),
      m_timeInState(0),
      m_currentSnrDb(0),
      m_currentCapacityBps(0),
      m_losCapacityBps(0),
      m_prevSnrDb(30.0),
      m_risActive(false),
      m_rsrpDbm(-50),
      m_angularOffsetDeg(0),
      m_snrDerivative(0),
      m_inPrecursor(false),
      m_updateInterval(MicroSeconds(100)),
      m_propagationDelay(MicroSeconds(100))
{
    NS_LOG_FUNCTION(this);
}

SubThzChannel::~SubThzChannel()
{
    NS_LOG_FUNCTION(this);
}

std::size_t
SubThzChannel::GetNDevices() const
{
    return m_devices.size();
}

Ptr<NetDevice>
SubThzChannel::GetDevice(std::size_t i) const
{
    return m_devices.at(i);
}

void
SubThzChannel::Attach(Ptr<NetDevice> device)
{
    NS_LOG_FUNCTION(this << device);
    NS_ASSERT_MSG(m_devices.size() < 2, "SubThzChannel is point-to-point (max 2 devices)");
    m_devices.push_back(device);
}

void
SubThzChannel::Initialize(const SubThzChannelParams& params, uint64_t seed)
{
    NS_LOG_FUNCTION(this << params.freqGhz << seed);
    m_params = params;
    m_state = SubThzLinkState::LOS;
    m_timeInState = 0;
    m_risActive = false;

    // Create random variables
    m_blockageInterarrival = CreateObject<ExponentialRandomVariable>();
    m_blockageInterarrival->SetAttribute("Mean", DoubleValue(1.0 / params.lambdaB));
    m_blockageInterarrival->SetStream(seed);

    m_recoveryInterarrival = CreateObject<ExponentialRandomVariable>();
    m_recoveryInterarrival->SetAttribute("Mean", DoubleValue(1.0 / params.muB));
    m_recoveryInterarrival->SetStream(seed + 1);

    m_precursorRv = CreateObject<UniformRandomVariable>();
    m_precursorRv->SetAttribute("Min", DoubleValue(2.0));
    m_precursorRv->SetAttribute("Max", DoubleValue(10.0));
    m_precursorRv->SetStream(seed + 2);

    m_noiseRv = CreateObject<NormalRandomVariable>();
    m_noiseRv->SetAttribute("Mean", DoubleValue(0.0));
    m_noiseRv->SetAttribute("Variance", DoubleValue(2.25)); // std=1.5
    m_noiseRv->SetStream(seed + 3);

    m_rsrpNoiseRv = CreateObject<NormalRandomVariable>();
    m_rsrpNoiseRv->SetAttribute("Mean", DoubleValue(0.0));
    m_rsrpNoiseRv->SetAttribute("Variance", DoubleValue(4.0)); // std=2.0
    m_rsrpNoiseRv->SetStream(seed + 4);

    // Compute LoS capacity
    double losSnr = ComputeSnr(false);
    m_losCapacityBps = ComputeCapacity(losSnr);
    m_currentSnrDb = losSnr;
    m_currentCapacityBps = m_losCapacityBps;
    m_prevSnrDb = losSnr;

    // Schedule first transition
    ScheduleNextTransition();

    // Schedule periodic updates
    m_updateEvent = Simulator::Schedule(m_updateInterval, &SubThzChannel::PeriodicUpdate, this);

    NS_LOG_INFO("SubThzChannel initialized: freq="
                << params.freqGhz << " GHz, LoS capacity=" << m_losCapacityBps / 1e9 << " Gbps"
                << ", λ_B=" << params.lambdaB << ", μ_B=" << params.muB);
    // std::cout << "DEBUG: SubThzChannel::Initialize done" << std::endl;
}

// ---- Physical Layer Computations ----

double
SubThzChannel::ComputeFspl() const
{
    double freqHz = m_params.freqGhz * 1e9;
    return 20.0 * std::log10(4.0 * M_PI * m_params.distanceM * freqHz / SPEED_OF_LIGHT_MPS);
}

double
SubThzChannel::ComputeAbsorptionLoss() const
{
    double freq = m_params.freqGhz;
    double d = m_params.distanceM;
    double rh = m_params.humidityPct / 100.0;

    // Simplified absorption coefficient (Np/m) - Jornet-Akyildiz model
    double alpha = 0.0;
    if (freq > 100 && freq < 130)
    {
        alpha = 0.01 * rh + 0.005;
    }
    else if (freq >= 130 && freq < 175)
    {
        alpha = 0.02 * rh + 0.008;
    }
    else if (freq >= 175 && freq < 200)
    {
        alpha = 0.05 * rh + 0.02; // Near water vapor peak
    }
    else if (freq >= 200 && freq <= 300)
    {
        alpha = 0.03 * rh + 0.01;
    }
    return 4.343 * alpha * d; // Np/m to dB
}

double
SubThzChannel::ComputeSnr(bool blocked) const
{
    double fsplDb = ComputeFspl();
    double absDb = ComputeAbsorptionLoss();
    double blockDb = blocked ? m_params.blockageLossDb : 0.0;

    double bwHz = m_params.bandwidthGhz * 1e9;
    double noisePsd = BOLTZMANN_CONST * NOISE_TEMPERATURE;
    double noiseDbm = 10.0 * std::log10(noisePsd * bwHz * 1000.0);

    double rxPowerDbm =
        m_params.txPowerDbm + m_params.txGainDbi + m_params.rxGainDbi - fsplDb - absDb - blockDb;

    // Add RIS gain if active during blockage
    if (blocked && m_risActive && m_params.risElements > 0)
    {
        rxPowerDbm += m_params.risGainDb;
    }

    return rxPowerDbm - noiseDbm;
}

double
SubThzChannel::SpectralEfficiency(double snrDb) const
{
    if (snrDb < -5.0)
    {
        return 0.0;
    }
    double snrLin = std::pow(10.0, snrDb / 10.0);
    double se = std::log2(1.0 + snrLin) * 0.75; // 0.75 coding efficiency
    return std::min(se, 10.0);                  // Cap at 256-QAM
}

double
SubThzChannel::ComputeCapacity(double snrDb) const
{
    double bwHz = m_params.bandwidthGhz * 1e9;
    return bwHz * SpectralEfficiency(snrDb);
}

// ---- State Queries ----

SubThzLinkState
SubThzChannel::GetLinkState() const
{
    return m_state;
}

double
SubThzChannel::GetCurrentSnrDb() const
{
    return m_currentSnrDb;
}

double
SubThzChannel::GetCurrentCapacityBps() const
{
    return m_currentCapacityBps;
}

double
SubThzChannel::GetLosCapacityBps() const
{
    return m_losCapacityBps;
}

bool
SubThzChannel::IsRisActive() const
{
    return m_risActive;
}

bool
SubThzChannel::InPrecursorPhase() const
{
    return m_inPrecursor;
}

BeamState
SubThzChannel::GetBeamState() const
{
    BeamState bs;
    bs.rsrpNorm = std::max(0.0, std::min(1.0, (m_rsrpDbm + 120.0) / 80.0));
    bs.angularOffsetDeg = m_angularOffsetDeg;
    bs.snrDerivative = m_snrDerivative;
    bs.rawRsrpDbm = m_rsrpDbm;
    bs.snrDb = m_currentSnrDb;
    return bs;
}

Time
SubThzChannel::GetDelay() const
{
    return m_propagationDelay;
}

void
SubThzChannel::SetPropagationDelay(Time delay)
{
    m_propagationDelay = delay;
}

const SubThzChannelParams&
SubThzChannel::GetParams() const
{
    return m_params;
}

void
SubThzChannel::SetLambdaB(double rate)
{
    m_params.lambdaB = rate;
    if (m_blockageInterarrival)
    {
        m_blockageInterarrival->SetAttribute("Mean", DoubleValue(1.0 / rate));
    }
}

void
SubThzChannel::SetRisElements(int elements)
{
    m_params.risElements = elements;
}

// ---- Event Handling ----

void
SubThzChannel::ScheduleNextTransition()
{
    // std::cout << "DEBUG: ScheduleNextTransition" << std::endl;
    double interval;
    if (m_state == SubThzLinkState::LOS)
    {
        interval = m_blockageInterarrival->GetValue();
        m_nextTransitionTime = Simulator::Now() + Seconds(interval);

        // Schedule precursor before LoS->Blocked transition
        double precursorMs = m_precursorRv->GetValue();
        m_precursorDuration = MilliSeconds(precursorMs);
    }
    else
    {
        interval = m_recoveryInterarrival->GetValue();
        m_nextTransitionTime = Simulator::Now() + Seconds(interval);
    }

    m_transitionEvent = Simulator::Schedule(Seconds(interval), &SubThzChannel::DoTransition, this);

    NS_LOG_DEBUG("SubThzChannel: next transition in "
                 << interval
                 << " s, state=" << (m_state == SubThzLinkState::LOS ? "LoS" : "Blocked"));
}

void
SubThzChannel::DoTransition()
{
    NS_LOG_FUNCTION(this);

    if (m_state == SubThzLinkState::LOS)
    {
        // LoS -> Blocked
        m_state = SubThzLinkState::BLOCKED;
        m_inPrecursor = false;

        // Activate RIS after reconfiguration latency
        if (m_params.risElements > 0)
        {
            m_risActive = false;
            m_risActivationEvent = Simulator::Schedule(MilliSeconds(m_params.risReconfigMs),
                                                       &SubThzChannel::ActivateRis,
                                                       this);
        }

        NS_LOG_INFO("SubThzChannel: BLOCKED at t=" << Simulator::Now().GetSeconds());
    }
    else
    {
        // Blocked -> LoS
        m_state = SubThzLinkState::LOS;
        m_risActive = false;
        if (m_risActivationEvent.IsPending())
        {
            Simulator::Cancel(m_risActivationEvent);
        }

        NS_LOG_INFO("SubThzChannel: LoS restored at t=" << Simulator::Now().GetSeconds());
    }

    m_timeInState = 0;

    // Update channel state immediately
    bool blocked = (m_state == SubThzLinkState::BLOCKED);
    m_currentSnrDb = ComputeSnr(blocked) + m_noiseRv->GetValue();
    m_currentCapacityBps = ComputeCapacity(m_currentSnrDb);

    m_stateChangeTrace(m_state, m_currentSnrDb, m_currentCapacityBps);
    m_capacityTrace(Simulator::Now().GetSeconds(), m_currentCapacityBps);

    // Schedule next transition
    ScheduleNextTransition();
}

void
SubThzChannel::ActivateRis()
{
    NS_LOG_FUNCTION(this);
    if (m_state == SubThzLinkState::BLOCKED)
    {
        m_risActive = true;
        // Recalculate capacity with RIS
        m_currentSnrDb = ComputeSnr(true) + m_noiseRv->GetValue();
        m_currentCapacityBps = ComputeCapacity(m_currentSnrDb);

        NS_LOG_INFO("SubThzChannel: RIS activated, capacity=" << m_currentCapacityBps / 1e9
                                                              << " Gbps");
        m_capacityTrace(Simulator::Now().GetSeconds(), m_currentCapacityBps);
    }
}

void
SubThzChannel::PeriodicUpdate()
{
    double dt = m_updateInterval.GetSeconds();
    m_timeInState += dt;

    bool blocked = (m_state == SubThzLinkState::BLOCKED);

    // Check precursor phase
    if (m_state == SubThzLinkState::LOS)
    {
        Time timeToBlock = m_nextTransitionTime - Simulator::Now();
        if (timeToBlock <= m_precursorDuration && timeToBlock > Seconds(0))
        {
            m_inPrecursor = true;
        }
        else
        {
            m_inPrecursor = false;
        }
    }
    else
    {
        m_inPrecursor = false;
    }

    // Compute SNR with noise
    m_prevSnrDb = m_currentSnrDb;
    m_currentSnrDb = ComputeSnr(blocked) + m_noiseRv->GetValue();

    // Apply precursor: gradual SNR decay before blockage
    if (m_inPrecursor)
    {
        Time timeToBlock = m_nextTransitionTime - Simulator::Now();
        double precursorTotal = m_precursorDuration.GetSeconds();
        double progress = 1.0 - (timeToBlock.GetSeconds() / precursorTotal);
        progress = std::max(0.0, std::min(1.0, progress));
        m_currentSnrDb -= 8.0 * progress; // Up to 8 dB decay
    }

    m_currentCapacityBps = ComputeCapacity(m_currentSnrDb);

    // Update beam tracking observables
    double losRsrp = m_params.txPowerDbm + m_params.txGainDbi - ComputeFspl();
    if (blocked)
    {
        m_rsrpDbm = losRsrp - m_params.blockageLossDb + m_rsrpNoiseRv->GetValue() * 1.5;
    }
    else if (m_inPrecursor)
    {
        Time timeToBlock = m_nextTransitionTime - Simulator::Now();
        double precursorTotal = m_precursorDuration.GetSeconds();
        double progress = 1.0 - (timeToBlock.GetSeconds() / precursorTotal);
        progress = std::max(0.0, std::min(1.0, progress));
        m_rsrpDbm = losRsrp - 8.0 * progress + m_rsrpNoiseRv->GetValue();
    }
    else
    {
        m_rsrpDbm = losRsrp + m_rsrpNoiseRv->GetValue();
    }

    // Angular offset
    m_angularOffsetDeg = m_rsrpNoiseRv->GetValue() * 0.1; // baseline jitter
    if (m_inPrecursor)
    {
        Time timeToBlock = m_nextTransitionTime - Simulator::Now();
        double precursorTotal = m_precursorDuration.GetSeconds();
        double progress = 1.0 - (timeToBlock.GetSeconds() / precursorTotal);
        m_angularOffsetDeg += 0.5 * std::max(0.0, progress);
    }

    // SNR derivative
    m_snrDerivative = (dt > 0) ? (m_currentSnrDb - m_prevSnrDb) / dt : 0.0;

    m_capacityTrace(Simulator::Now().GetSeconds(), m_currentCapacityBps);

    // Reschedule periodic update
    m_updateEvent = Simulator::Schedule(m_updateInterval, &SubThzChannel::PeriodicUpdate, this);
}

void
SubThzChannel::FluidStep(double t, double dt)
{
    if (!m_fluidMode)
    {
        // First call: switch to fluid mode, cancel any scheduled events
        m_fluidMode = true;
        if (m_transitionEvent.IsPending())
        {
            Simulator::Cancel(m_transitionEvent);
        }
        if (m_updateEvent.IsPending())
        {
            Simulator::Cancel(m_updateEvent);
        }
        if (m_risActivationEvent.IsPending())
        {
            Simulator::Cancel(m_risActivationEvent);
        }
        // Pre-generate first transition time (only for stochastic mode)
        if (!m_params.deterministicBlockage)
        {
            if (m_state == SubThzLinkState::LOS)
            {
                m_nextBlockageTime = m_blockageInterarrival->GetValue();
            }
            else
            {
                m_nextRecoveryTime = m_recoveryInterarrival->GetValue();
            }
        }
    }

    if (m_params.deterministicBlockage)
    {
        // Deterministic blockage trace (Paper Scenario S1)
        // Check if current time falls within any blockage event
        double rampFactor = 1.0; // 1.0 = full LoS, 0.0 = full blockage
        bool inBlockage = false;
        m_inPrecursor = false;

        // Fixed 10 ms precursor for deterministic mode — long enough for the
        // predictor's sliding window (5 ms) plus the wired feedback delay (5 ms)
        // so that the carrying-capacity signal reaches the sender before blockage.
        constexpr double kDetPrecursorSec = 0.010; // 10 ms

        for (double bTime : m_params.blockageTimes)
        {
            double bEnd = bTime + m_params.blockageDurationS;
            double ramp = m_params.blockageRampS;

            if (t >= bTime - ramp && t < bTime)
            {
                // Down-ramp: linear transition LoS -> blocked
                double progress = (t - (bTime - ramp)) / ramp;
                rampFactor = std::min(rampFactor, 1.0 - progress * (1.0 - m_params.blockedRateFraction));
                m_inPrecursor = true;
            }
            else if (t >= bTime && t < bEnd)
            {
                // Fully blocked
                rampFactor = std::min(rampFactor, m_params.blockedRateFraction);
                inBlockage = true;
            }
            else if (t >= bEnd && t < bEnd + ramp)
            {
                // Up-ramp: linear transition blocked -> LoS
                double progress = (t - bEnd) / ramp;
                rampFactor = std::min(rampFactor, m_params.blockedRateFraction + progress * (1.0 - m_params.blockedRateFraction));
            }
            // Check precursor window (before down-ramp)
            if (t >= bTime - ramp - kDetPrecursorSec && t < bTime - ramp)
            {
                m_inPrecursor = true;
            }
        }

        m_state = inBlockage ? SubThzLinkState::BLOCKED : SubThzLinkState::LOS;

        // Precursor progress (for beam-state degradation, NOT capacity)
        double precursorProgress = 0.0;
        if (m_inPrecursor && !inBlockage && rampFactor >= 1.0)
        {
            for (double bTime : m_params.blockageTimes)
            {
                double ramp = m_params.blockageRampS;
                double pStart = bTime - ramp - kDetPrecursorSec;
                double pEnd = bTime - ramp;
                if (t >= pStart && t < pEnd && kDetPrecursorSec > 0)
                {
                    precursorProgress = (t - pStart) / kDetPrecursorSec;
                    break;
                }
            }
            precursorProgress = std::max(0.0, std::min(1.0, precursorProgress));
            // Capacity remains at LoS during precursor -- only observables change
        }

        // Compute capacity as direct fraction of LoS capacity
        // (Paper: 20 -> 2 Gbps means rampFactor = 0.1 gives 10% of LoS rate)
        m_prevSnrDb = m_currentSnrDb;
        double losSnr = ComputeSnr(false);
        m_currentCapacityBps = rampFactor * m_losCapacityBps;
        // Back-compute SNR for beam-state observables
        m_currentSnrDb = losSnr + 10.0 * std::log10(std::max(rampFactor, 1e-6)) + m_noiseRv->GetValue() * 0.5;
        // During precursor, SNR derivative reflects impending degradation
        // (observable by the predictor but not yet affecting actual capacity)
        if (precursorProgress > 0)
        {
            m_currentSnrDb -= 25.0 * precursorProgress;  // Up to 25 dB apparent SNR dip
        }
        m_snrDerivative = (dt > 0) ? (m_currentSnrDb - m_prevSnrDb) / dt : 0.0;

        // Beam tracking observables
        double losRsrp = m_params.txPowerDbm + m_params.txGainDbi - ComputeFspl();
        m_rsrpDbm = losRsrp - (1.0 - rampFactor) * m_params.blockageLossDb + m_rsrpNoiseRv->GetValue();
        m_angularOffsetDeg = m_rsrpNoiseRv->GetValue() * 0.1;
        if (precursorProgress > 0)
        {
            // Precursor: gradual angular drift + RSRP dip observable by predictor
            m_angularOffsetDeg += 1.5 * precursorProgress;   // Up to 1.5°
            m_rsrpDbm -= 25.0 * precursorProgress;           // Up to 25 dB RSRP dip
        }

        m_timeInState += dt;
        return;
    }

    // Stochastic Markov mode (original code)
    // Check for state transition
    if (m_state == SubThzLinkState::LOS && t >= m_nextBlockageTime)
    {
        m_state = SubThzLinkState::BLOCKED;
        m_inPrecursor = false;
        m_timeInState = 0;
        m_risActive = false;
        m_nextRecoveryTime = t + m_recoveryInterarrival->GetValue();
        if (m_params.risElements > 0)
        {
            m_risActive = false; // will activate after reconfig delay
        }
    }
    else if (m_state == SubThzLinkState::BLOCKED && t >= m_nextRecoveryTime)
    {
        m_state = SubThzLinkState::LOS;
        m_inPrecursor = false;
        m_risActive = false;
        m_timeInState = 0;
        m_nextBlockageTime = t + m_blockageInterarrival->GetValue();
    }

    // RIS activation check
    if (m_state == SubThzLinkState::BLOCKED && m_params.risElements > 0 && !m_risActive)
    {
        if (m_timeInState >= m_params.risReconfigMs / 1000.0)
        {
            m_risActive = true;
        }
    }

    m_timeInState += dt;
    bool blocked = (m_state == SubThzLinkState::BLOCKED);

    // Precursor detection
    if (m_state == SubThzLinkState::LOS)
    {
        double timeToBlock = m_nextBlockageTime - t;
        double precursorSec = m_precursorDuration.GetSeconds();
        m_inPrecursor = (timeToBlock > 0 && timeToBlock <= precursorSec);
    }
    else
    {
        m_inPrecursor = false;
    }

    // SNR and capacity
    m_prevSnrDb = m_currentSnrDb;
    m_currentSnrDb = ComputeSnr(blocked) + m_noiseRv->GetValue();
    if (m_inPrecursor)
    {
        double timeToBlock = m_nextBlockageTime - t;
        double progress = 1.0 - (timeToBlock / m_precursorDuration.GetSeconds());
        progress = std::max(0.0, std::min(1.0, progress));
        m_currentSnrDb -= 8.0 * progress;
    }
    m_currentCapacityBps = ComputeCapacity(m_currentSnrDb);
    m_snrDerivative = (dt > 0) ? (m_currentSnrDb - m_prevSnrDb) / dt : 0.0;

    // Beam tracking observables
    double losRsrp = m_params.txPowerDbm + m_params.txGainDbi - ComputeFspl();
    if (blocked)
    {
        m_rsrpDbm = losRsrp - m_params.blockageLossDb + m_rsrpNoiseRv->GetValue() * 1.5;
    }
    else if (m_inPrecursor)
    {
        double timeToBlock = m_nextBlockageTime - t;
        double progress = 1.0 - (timeToBlock / m_precursorDuration.GetSeconds());
        m_rsrpDbm = losRsrp - 8.0 * std::max(0.0, progress) + m_rsrpNoiseRv->GetValue();
    }
    else
    {
        m_rsrpDbm = losRsrp + m_rsrpNoiseRv->GetValue();
    }

    m_angularOffsetDeg = m_rsrpNoiseRv->GetValue() * 0.1;
    if (m_inPrecursor)
    {
        double timeToBlock = m_nextBlockageTime - t;
        double progress = 1.0 - (timeToBlock / m_precursorDuration.GetSeconds());
        m_angularOffsetDeg += 0.5 * std::max(0.0, progress);
    }
}
} // namespace ns3
