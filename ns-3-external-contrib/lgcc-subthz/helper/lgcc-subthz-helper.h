// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-subthz-helper.h
 *
 * Helper class for setting up LGCC sub-THz simulations in ns-3.
 */

#ifndef LGCC_SUBTHZ_HELPER_H
#define LGCC_SUBTHZ_HELPER_H

#include "ns3/blockage-predictor.h"
#include "ns3/comparison-senders.h"
#include "ns3/internet-stack-helper.h"
#include "ns3/ipv4-address-helper.h"
#include "ns3/lgcc-red-queue.h"
#include "ns3/lgcc-router.h"
#include "ns3/lgcc-sender.h"
#include "ns3/net-device-container.h"
#include "ns3/node-container.h"
#include "ns3/point-to-point-helper.h"
#include "ns3/sub-thz-channel.h"
#include "ns3/sub-thz-net-device.h"

#include <fstream>
#include <string>
#include <vector>

namespace ns3
{

// ============================================================
//  Simulation Configuration
// ============================================================
struct LgccSimConfig
{
    std::string topology = "multihop"; // single, twohop, multihop
    int numFlows = 1;
    double durationS = 20.0;     // Paper Table II: 20 s unless stated otherwise
    double freqGhz = 140.0;
    double lambdaB = 1.0;
    bool useRis = true;
    double tauMs = 1.0;         // Paper Table II: τ = 1 ms by default
    bool predictorHeuristic = true; // true = sensing/heuristic, false = learned/GRU
    // Trained GRU weights for the learned predictor (loaded when predictorHeuristic
    // is false). Path relative to the ns-3 run cwd. Empty => random weights.
    std::string gruWeightsPath = "../ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt";
    double slopeMultiplier = 1500.0; // Frozen after Batch A sweep (was 3000)
    double persistenceFilterMs = 0.0; // Persistence filter: require low pLos for this long
    double forecastErrorFraction = 0.0; // S3: normalized forecast MAE ε ∈ [0,1]
    uint64_t seed = 42;
    int numSeeds = 10;           // Paper Table II: at least 10 per scenario
    std::string outputDir = "results";
    double dtMs = 0.1;          // Paper Table II: 0.1 ms update interval

    // Link parameters
    double wiredRateGbps = 100.0;
    double wiredDelayMs = 5.0;   // Paper Table II: E2E base RTT = 10 ms (5 ms one-way)
    double subthzDelayMs = 0.5;  // Paper Table II: local split-loop RTT = 1 ms (0.5 ms one-way)
    double bufferSizeBytes = 500000;
    double mssBytes = 1500;

    // Deterministic blockage configuration (for scenario S1)
    bool deterministicBlockage = false;
    std::vector<double> blockageTimes;
    double blockageDurationS = 0.010;
    double blockageRampS = 0.00025;
    double blockedRateFraction = 0.1;

    // S5: Control flow (flow 0) burst parameters
    bool hasControlFlow = false;
    double controlFlowBurstBytes = 0;   // 200 kB per burst
    double controlFlowIntervalS = 0;    // 1 ms between bursts
    double controlFlowDeadlineS = 0.002; // 2 ms deadline budget

    // S2: 3-state Markov service process
    bool markov3State = false;
    std::vector<double> markovRateFractions; // e.g. {1.0, 0.5, 0.1}
    std::vector<double> markovHoldingTimesMs; // e.g. {150, 40, 15}

    // S4: Blockage correlation across hops
    double blockageCorrelation = 0.0; // ρ ∈ [0,1]: 0=independent, 1=fully correlated
};

// ============================================================
//  Simulation Metrics
// ============================================================
struct LgccSimMetrics
{
    std::string algorithmName;
    std::string topologyName;
    double freqGhz;
    int numFlows;

    // Time series
    std::vector<double> timestamps;
    std::vector<double> sendRates;
    std::vector<double> linkCapacities;
    std::vector<double> queueDelays;
    std::vector<double> e2eDelays;
    std::vector<double> fairnessIndices;
    std::vector<int> blockageStates;
    std::vector<double> carryingCapacities;
    std::vector<std::vector<double>> perFlowRateVecs; // [flow][time_idx]
    std::vector<double> controlFlowDelays; // S5: per-sample delay for flow 0

    // Summary
    double avgThroughput = 0;
    double utilization = 0;
    double delayP50 = 0;
    double delayP99 = 0;
    double qDelayP50 = 0;
    double qDelayP99 = 0;
    double maxQueueDelay = 0;
    double qDelayP999 = 0;
    double avgRecoveryTimeS = 0;
    double avgFairness = 0;

    void ComputeSummary();
    void SaveToCsv(const std::string& filename) const;
};

// ============================================================
//  LgccSubthzHelper: Fluid-model simulation helper
//
//  This helper provides two modes of operation:
//
//  1. Fluid model (RunFluidSimulation): Fast simulation using
//     the LGCC rate equations directly, with ns-3 event scheduling
//     only for channel state transitions. This is the primary mode
//     for generating paper results.
//
//  2. Packet-level (SetupPacketSimulation): Full ns-3 packet
//     simulation using nodes, devices, and applications. More
//     realistic but slower.
// ============================================================
class LgccSubthzHelper
{
  public:
    LgccSubthzHelper();

    // ---- Fluid Model Simulation ----

    /**
     * Run a complete fluid-model simulation for one algorithm.
     */
    LgccSimMetrics RunFluidSimulation(const LgccSimConfig& cfg, uint8_t algId);

    /**
     * Run all algorithms and return results.
     */
    std::vector<LgccSimMetrics> RunAllAlgorithms(const LgccSimConfig& cfg);

    // ---- Packet-Level Simulation Setup ----

    /**
     * Set up a packet-level ns-3 simulation topology.
     * Returns the node container.
     */
    NodeContainer SetupPacketSimulation(const LgccSimConfig& cfg);

    /**
     * Install LGCC sender/receiver applications on nodes.
     */
    void InstallLgccApplications(NodeContainer nodes, const LgccSimConfig& cfg, CcAlgorithm alg);

    // ---- Sub-THz Link Helpers ----

    /**
     * Create a sub-THz link between two nodes.
     */
    NetDeviceContainer CreateSubThzLink(Ptr<Node> a,
                                        Ptr<Node> b,
                                        const SubThzChannelParams& params,
                                        uint64_t seed);

    // ---- Output Helpers ----

    static void PrintSummaryTable(const std::vector<LgccSimMetrics>& results);
    static void SaveLatexTable(const std::vector<LgccSimMetrics>& results,
                               const std::string& filename);

  private:
    /**
     * Set up loop states for fluid simulation.
     */
    std::vector<LgccLoopState> SetupLoops(const LgccSimConfig& cfg, uint8_t algId);

    /**
     * Run comparison algorithm (ABC/BBR/CUBIC) in fluid model.
     */
    LgccSimMetrics RunComparisonFluid(const LgccSimConfig& cfg, uint8_t algId);
};

} // namespace ns3

#endif // LGCC_SUBTHZ_HELPER_H
