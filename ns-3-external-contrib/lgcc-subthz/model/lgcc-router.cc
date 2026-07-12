// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-router.cc
 *
 * LGCC Router implementation with fluid-model simulation loop.
 */

#include "lgcc-router.h"

#include "comparison-senders.h"

#include <fstream>

// Temporary debug trace for predictive-mode audit.
// Set to non-null via LgccRouter::EnableDebugTrace() to dump per-step internals.
static std::ofstream* g_debugTrace = nullptr;

#include "ns3/log.h"
#include "ns3/simulator.h"

#include <limits>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("LgccRouter");
NS_OBJECT_ENSURE_REGISTERED(LgccRouter);

// ============================================================
//  LgccLoopState Implementation
// ============================================================

void
LgccLoopState::Initialize(uint32_t id,
                          bool wireless,
                          int numFlows,
                          double linkRate,
                          double bufferBytes)
{
    loopId = id;
    isWireless = wireless;
    linkRateBps = linkRate;
    carryingCapacity = linkRate;
    propagationDelayS = wireless ? 0.0001 : 0.001;

    queue = CreateObject<LgccRedQueue>();
    // Paper Table II: minth=1 packet (1500B), maxth=75 kB
    queue->Initialize(bufferBytes, 75000.0, 1500.0);

    senders.resize(numFlows);
    for (auto& s : senders)
    {
        s.Init(linkRate);
    }

    if (wireless)
    {
        predictor = CreateObject<BlockagePredictor>();
        // Predictor is initialized later by the helper with the correct
        // mode (heuristic for sensing, GRU for learned).  Default: heuristic.
        predictor->Initialize(true);
    }
}

void
LgccLoopState::InitDelayLine(double rttS, double dtS)
{
    delayLineLen = std::max(1, static_cast<int>(std::round(rttS / dtS)));
    capacityDelayLine.resize(delayLineLen, linkRateBps);
    delayLineHead = 0;
}

void
LgccLoopState::PushCapacity(double cap)
{
    capacityDelayLine[delayLineHead] = cap;
    delayLineHead = (delayLineHead + 1) % delayLineLen;
}

double
LgccLoopState::GetDelayedCapacity(int lookAheadSteps) const
{
    // Head points to the oldest entry. lookAheadSteps=0 returns the oldest (full RTT delay).
    // lookAheadSteps = delayLineLen-1 returns the newest (no delay).
    int idx = (delayLineHead + lookAheadSteps) % delayLineLen;
    return capacityDelayLine[idx];
}

// ============================================================
//  LgccRouter Implementation
// ============================================================

TypeId
LgccRouter::GetTypeId()
{
    static TypeId tid = TypeId("ns3::LgccRouter")
                            .SetParent<Object>()
                            .SetGroupName("LgccSubthz")
                            .AddConstructor<LgccRouter>();
    return tid;
}

LgccRouter::LgccRouter()
    : m_loops(nullptr),
      m_numFlows(1),
      m_prevSnrDb(30.0),
      m_bufferSizeBytes(500000)
{
}

LgccRouter::~LgccRouter()
{
}

void
LgccRouter::EnableDebugTrace(const std::string& path)
{
    if (g_debugTrace)
    {
        delete g_debugTrace;
    }
    g_debugTrace = new std::ofstream(path);
    *g_debugTrace << "time,pLosRaw,pLosSmoothed,w,extrapolCap,blockedCap,predictedCap,carryingCap,linkCap,rsrpNorm,angDeg,snrDeriv\n";
}

void
LgccRouter::DisableDebugTrace()
{
    if (g_debugTrace)
    {
        g_debugTrace->close();
        delete g_debugTrace;
        g_debugTrace = nullptr;
    }
}

void
LgccRouter::SetLoops(std::vector<LgccLoopState>& loops)
{
    m_loops = &loops;
    if (!loops.empty() && !loops[0].senders.empty())
    {
        m_numFlows = static_cast<int>(loops[0].senders.size());
    }
}

void
LgccRouter::UpdateCarryingCapacities(CcAlgorithm alg, double tauMs, double t, double dt)
{
    int numLoops = static_cast<int>(m_loops->size());

    for (int i = numLoops - 1; i >= 0; i--)
    {
        auto& loop = (*m_loops)[i];
        double linkCap;
        if (loop.isWireless && loop.channel)
        {
            linkCap = loop.channel->GetCurrentCapacityBps();
        }
        else
        {
            linkCap = loop.linkRateBps;
        }

        // Carrying capacity = min(next_loop_rate, link_capacity)
        double nextRate = (i < numLoops - 1) ? (*m_loops)[i + 1].carryingCapacity : linkCap;

        switch (alg)
        {
        case CcAlgorithm::LGCC_PREDICTIVE: {
            if (loop.isWireless && loop.channel && loop.predictor)
            {
                BeamState bs = loop.channel->GetBeamState();
                loop.predictor->AddObservation(bs);
                double pLosRaw = loop.predictor->Predict();

                // EWMA smoothing of pLos: suppresses per-step noise while
                // preserving the multi-ms precursor trend.
                constexpr double pLosAlpha = 0.10;
                loop.smoothedPLos = pLosAlpha * pLosRaw + (1.0 - pLosAlpha) * loop.smoothedPLos;
                double pLos = loop.smoothedPLos;

                // Persistence filter: only act on low pLos if it persists
                // for at least persistenceSteps consecutive steps.
                constexpr double pLosLowThresh = 0.7;
                if (pLos < pLosLowThresh)
                {
                    loop.lowPLosCount++;
                }
                else
                {
                    loop.lowPLosCount = 0;
                }
                // If persistence not met, override pLos to LoS (1.0)
                if (loop.persistenceSteps > 0 && loop.lowPLosCount < loop.persistenceSteps)
                {
                    pLos = 1.0;
                }

                // EWMA capacity tracking
                constexpr double ewmaAlpha = 0.3;
                double prevSmooth = loop.smoothCapacity;
                if (prevSmooth <= 0)
                {
                    loop.smoothCapacity = linkCap;
                    loop.capDerivative = 0;
                }
                else
                {
                    loop.smoothCapacity = ewmaAlpha * linkCap + (1.0 - ewmaAlpha) * prevSmooth;
                    if (dt > 0)
                    {
                        loop.capDerivative = (loop.smoothCapacity - prevSmooth) / dt;
                    }
                }

                // Conservative lower-confidence service forecast (Eq. 3)
                // Soft-threshold blend: sigmoid crossover at pLos = 0.7.
                //   pLos > 0.8  → virtually pure extrapolation (LoS)
                //   pLos ≈ 0.7  → 50/50 mix
                //   pLos < 0.6  → virtually pure blocked capacity
                double tauS = tauMs / 1000.0;
                double extrapolCap = loop.smoothCapacity + tauS * loop.capDerivative;
                extrapolCap = std::max(extrapolCap, 0.0);

                double blockedCap;
                if (loop.channel->GetParams().deterministicBlockage)
                {
                    blockedCap = loop.channel->GetParams().blockedRateFraction
                                 * loop.channel->GetLosCapacityBps();
                }
                else
                {
                    // Pre-blockage forecast: use the NO-RIS blocked capacity.
                    // Rationale: the sender backs off *before* blockage onset,
                    // when RIS has not yet been activated (reconfiguration
                    // takes risReconfigMs ≈ 0.5 ms after blockage is detected).
                    // Including RIS here would predict ~19 G blocked capacity,
                    // making the preemptive backoff negligible.  The oracle
                    // uses the same no-RIS assumption for consistency.
                    double blockedSnr = loop.channel->ComputeSnr(true);
                    blockedCap = loop.channel->ComputeCapacity(blockedSnr);
                }

                // Sigmoid weight: w ≈ 1 for pLos > 0.8, ≈ 0 for pLos < 0.6
                double w = 1.0 / (1.0 + std::exp(-20.0 * (pLos - 0.7)));
                double predictedCap = w * extrapolCap + (1.0 - w) * blockedCap;

                // Paper Table II: k_min = 0.5 Gb/s, k_max = nominal peak rate
                constexpr double kMinBps = 0.5e9;
                double kMax = loop.linkRateBps;
                predictedCap = std::max(kMinBps, std::min(predictedCap, kMax));

                // Outage hold-down mode (Algorithm 1, lines 5-9)
                constexpr double cOut = 1.0e9;
                if (predictedCap <= cOut)
                {
                    loop.carryingCapacity = kMinBps;
                }
                else
                {
                    loop.carryingCapacity = std::min(nextRate, predictedCap);
                }

                // --- Debug trace ---
                if (g_debugTrace && g_debugTrace->is_open())
                {
                    *g_debugTrace << t << "," << pLosRaw << "," << pLos << "," << w
                                  << "," << extrapolCap << "," << blockedCap
                                  << "," << predictedCap << "," << loop.carryingCapacity
                                  << "," << linkCap << "," << bs.rsrpNorm
                                  << "," << bs.angularOffsetDeg << "," << bs.snrDerivative
                                  << "\n";
                }
            }
            else
            {
                loop.carryingCapacity = std::min(nextRate, linkCap);
            }
            break;
        }
        case CcAlgorithm::LGCC_REACTIVE: {
            loop.carryingCapacity = std::min(nextRate, linkCap);
            break;
        }
        case CcAlgorithm::ORACLE: {
            if (loop.isWireless && loop.channel)
            {
                double futureCap = linkCap;
                if (loop.channel->InPrecursorPhase())
                {
                    if (loop.channel->GetParams().deterministicBlockage)
                    {
                        futureCap = loop.channel->GetParams().blockedRateFraction
                                    * loop.channel->GetLosCapacityBps();
                    }
                    else
                    {
                        double blockedSnr = loop.channel->ComputeSnr(true);
                        futureCap = loop.channel->ComputeCapacity(blockedSnr);
                    }
                }
                constexpr double kMinBps = 0.5e9;
                double kMax = loop.linkRateBps;
                futureCap = std::max(kMinBps, std::min(futureCap, kMax));
                loop.carryingCapacity = std::min(nextRate, futureCap);
            }
            else
            {
                loop.carryingCapacity = std::min(nextRate, linkCap);
            }
            break;
        }
        }
    }
}

LgccRouter::StepResult
LgccRouter::RunStep(double t, double dt, CcAlgorithm alg, double tauMs)
{
    StepResult result;
    result.aggregateRate = 0;
    result.bottleneckDelay = 0;
    result.e2eDelay = 0;
    result.perFlowRates.resize(m_numFlows, 0);
    result.anyBlocked = false;

    int numLoops = static_cast<int>(m_loops->size());

    // Update channels
    for (auto& loop : *m_loops)
    {
        if (loop.isWireless && loop.channel)
        {
            // Channel updates itself via ns-3 scheduler events
            // We just read the current state
            if (loop.channel->GetLinkState() == SubThzLinkState::BLOCKED)
            {
                result.anyBlocked = true;
            }
        }
    }

    // Update carrying capacities (at the proxy, real-time)
    UpdateCarryingCapacities(alg, tauMs, t, dt);

    // Push carrying capacities into delay lines and record delayed values
    for (auto& loop : *m_loops)
    {
        loop.PushCapacity(loop.carryingCapacity);
    }

    // Update sender rates and queue dynamics
    for (int i = 0; i < numLoops; i++)
    {
        auto& loop = (*m_loops)[i];
        double linkCap;
        if (loop.isWireless && loop.channel)
        {
            linkCap = loop.channel->GetCurrentCapacityBps();
        }
        else
        {
            linkCap = loop.linkRateBps;
        }

        double totalSendRate = 0;
        // The sender sees carrying capacity delayed by the wired backhaul delay.
        // For LGCC-P: the proxy predicts τ ms ahead, partially compensating.
        //   lookAhead = τ/dt steps, bounded by delayLineLen-1.
        // For LGCC-R: no prediction → lookAhead = 0 → full delay.
        int lookAheadSteps = 0;
        if (alg == CcAlgorithm::LGCC_PREDICTIVE || alg == CcAlgorithm::ORACLE)
        {
            lookAheadSteps = static_cast<int>(tauMs / 1000.0 / dt);
            lookAheadSteps = std::min(lookAheadSteps, std::max(0, loop.delayLineLen - 1));
        }
        double delayedK = loop.GetDelayedCapacity(lookAheadSteps);
        double perFlowK = delayedK / m_numFlows;
        for (int f = 0; f < m_numFlows; f++)
        {
            double ecnFraction = loop.queue->ComputeMarkingProbability();

            // LGCC rate update (Paper Eq. 9/14) with per-flow carrying capacity
            loop.senders[f].UpdateRate(ecnFraction, perFlowK);

            // Sender does NOT know the real-time link capacity; it sends at
            // whatever rate the LGCC equation produces.  Queue handles overflow.
            double flowRate = std::max(0.0, loop.senders[f].x);
            loop.senders[f].x = flowRate;
            totalSendRate += flowRate;
        }

        // Record per-flow rates from first loop
        if (i == 0)
        {
            for (int f = 0; f < m_numFlows; f++)
            {
                result.perFlowRates[f] = loop.senders[f].x;
            }
        }

        // Queue dynamics: queue absorbs the mismatch between sender rate and link capacity.
        // This is the key mechanism: when sender hasn't yet received the capacity drop signal
        // (due to RTT delay), it will overshoot, and the queue fills up.
        double arrivingBytes = std::min(totalSendRate, loop.linkRateBps) * dt / 8.0;
        double serviceBytes = linkCap * dt / 8.0;

        if (arrivingBytes > serviceBytes)
        {
            loop.queue->Enqueue(arrivingBytes - serviceBytes, linkCap);
        }
        else
        {
            loop.queue->Dequeue(serviceBytes - arrivingBytes);
        }

        double qDelay = loop.queue->GetQueuingDelay(linkCap);
        result.e2eDelay += qDelay + loop.propagationDelayS;
        result.bottleneckDelay = std::max(result.bottleneckDelay, qDelay);
    }

    // Aggregate rate from first loop
    for (int f = 0; f < m_numFlows; f++)
    {
        result.aggregateRate += result.perFlowRates[f];
    }

    // Reference link capacity: bottleneck (minimum) across all loops
    result.linkCapacity = std::numeric_limits<double>::max();
    for (auto& loop : *m_loops)
    {
        double cap = loop.isWireless && loop.channel ? loop.channel->GetCurrentCapacityBps()
                                                     : loop.linkRateBps;
        result.linkCapacity = std::min(result.linkCapacity, cap);
    }

    // Goodput: physical link cannot deliver more than its capacity
    result.aggregateRate = std::min(result.aggregateRate, result.linkCapacity);

    return result;
}

} // namespace ns3
