// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-router.h
 *
 * LGCC Router: Connection-splitting proxy that manages one LGCC loop.
 *
 * Implements the architecture from Fig. 6 of the LGCC paper.
 * Each router terminates and re-originates transport connections,
 * forming a chain of LGCC congestion control loops.
 */

#ifndef LGCC_ROUTER_H
#define LGCC_ROUTER_H

#include "blockage-predictor.h"
#include "lgcc-red-queue.h"
#include "lgcc-sender.h"
#include "sub-thz-channel.h"

#include "ns3/node.h"
#include "ns3/nstime.h"
#include "ns3/object.h"
#include "ns3/traced-callback.h"

#include <string>
#include <vector>

namespace ns3
{

/**
 * LgccLoopState: Complete state for one LGCC congestion control loop.
 *
 * Used by the experiment runner to manage simulation without
 * full ns-3 packet-level simulation (fluid model).
 */
struct LgccLoopState
{
    uint32_t loopId;
    bool isWireless;

    // Channel (only for wireless loops)
    Ptr<SubThzChannel> channel;

    // Queue
    Ptr<LgccRedQueue> queue;

    // Predictor (only for wireless loops)
    Ptr<BlockagePredictor> predictor;

    // Per-flow sender state
    std::vector<LgccFlowState> senders;

    // Link parameters
    double linkRateBps;
    double propagationDelayS;
    double carryingCapacity;

    // EWMA capacity tracking (Paper Eq. 7)
    double smoothCapacity = 0;
    double capDerivative = 0;

    // EWMA pLos smoothing (prevents noise-induced CC oscillation)
    double smoothedPLos = 1.0;

    // Persistence filter: require pLos < threshold for N consecutive steps
    int lowPLosCount = 0;       // consecutive steps with smoothedPLos < 0.7
    int persistenceSteps = 0;   // required count (set from cfg.persistenceFilterMs / dt)

    // Feedback delay line: carrying capacity seen by the sender is delayed by loop RTT.
    // For predictive LGCC, the effective delay is max(0, RTT - τ).
    std::vector<double> capacityDelayLine;
    int delayLineHead = 0;
    int delayLineLen = 0;  // number of slots = RTT / dt

    void InitDelayLine(double rttS, double dtS);
    void PushCapacity(double cap);
    double GetDelayedCapacity(int lookAheadSteps = 0) const;

    void Initialize(uint32_t id, bool wireless, int numFlows, double linkRate, double bufferBytes);
};

/**
 * LgccRouter: Manages carrying capacity chaining between loops.
 *
 * This is a simulation-level object (not an ns-3 Node) that
 * orchestrates the LGCC loop chain for fluid-model experiments.
 */
class LgccRouter : public Object
{
  public:
    static TypeId GetTypeId();

    LgccRouter();
    ~LgccRouter() override;

    /**
     * Initialize the router with a set of loops.
     */
    void SetLoops(std::vector<LgccLoopState>& loops);

    /**
     * Run one simulation timestep.
     * Updates channels, carrying capacities, and sender rates.
     *
     * @param t Current simulation time (seconds)
     * @param dt Timestep duration (seconds)
     * @param alg Congestion control algorithm to use
     * @param tauMs Prediction horizon in ms
     * @return Aggregate send rate, bottleneck delay, e2e delay, per-flow rates
     */
    struct StepResult
    {
        double aggregateRate;
        double bottleneckDelay;
        double e2eDelay;
        std::vector<double> perFlowRates;
        double linkCapacity;
        bool anyBlocked;
    };

    StepResult RunStep(double t, double dt, CcAlgorithm alg, double tauMs);

    /** Enable/disable per-step debug trace to a CSV file. */
    static void EnableDebugTrace(const std::string& path);
    static void DisableDebugTrace();

  private:
    void UpdateCarryingCapacities(CcAlgorithm alg, double tauMs, double t, double dt);
    void UpdateSenderRates(double dt, CcAlgorithm alg);

    std::vector<LgccLoopState>* m_loops;
    int m_numFlows;
    double m_prevSnrDb;
    double m_bufferSizeBytes;
};

} // namespace ns3

#endif // LGCC_ROUTER_H
