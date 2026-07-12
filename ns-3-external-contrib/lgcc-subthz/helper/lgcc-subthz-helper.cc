// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-subthz-helper.cc
 *
 * Helper implementation: fluid-model simulation and packet-level setup.
 */

#include "lgcc-subthz-helper.h"

#include "ns3/inet-socket-address.h"
#include "ns3/internet-stack-helper.h"
#include "ns3/ipv4-address-helper.h"
#include "ns3/lgcc-receiver.h"
#include "ns3/log.h"
#include "ns3/point-to-point-helper.h"
#include "ns3/simulator.h"
#include "ns3/string.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <sstream>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("LgccSubthzHelper");

// ============================================================
//  LgccSimMetrics
// ============================================================

void
LgccSimMetrics::ComputeSummary()
{
    if (sendRates.empty())
    {
        return;
    }

    avgThroughput = std::accumulate(sendRates.begin(), sendRates.end(), 0.0) / sendRates.size();

    double avgCap = 0;
    int capCount = 0;
    for (auto c : linkCapacities)
    {
        if (c > 0)
        {
            avgCap += c;
            capCount++;
        }
    }
    avgCap /= std::max(1, capCount);
    utilization = (avgCap > 0) ? avgThroughput / avgCap * 100.0 : 0;

    if (!e2eDelays.empty())
    {
        auto sorted = e2eDelays;
        std::sort(sorted.begin(), sorted.end());
        delayP50 = sorted[sorted.size() / 2];
        delayP99 = sorted[static_cast<size_t>(sorted.size() * 0.99)];
    }
    if (!queueDelays.empty())
    {
        auto sorted = queueDelays;
        std::sort(sorted.begin(), sorted.end());
        qDelayP50 = sorted[sorted.size() / 2];
        qDelayP99 = sorted[static_cast<size_t>(sorted.size() * 0.99)];
        qDelayP999 = sorted[std::min(static_cast<size_t>(sorted.size() * 0.999),
                                      sorted.size() - 1)];
        maxQueueDelay = sorted.back();
    }

    // Recovery time: average time from blockage end to queue drain (< 0.1 ms)
    if (blockageStates.size() == timestamps.size() && timestamps.size() > 1)
    {
        double totalRecovery = 0;
        int recoveryCount = 0;
        for (size_t i = 1; i < blockageStates.size(); i++)
        {
            // Detect blockage END: 0 -> 1 transition
            if (blockageStates[i] == 1 && blockageStates[i - 1] == 0)
            {
                double tEnd = timestamps[i];
                // Find when queue delay drops below 0.1 ms
                for (size_t j = i; j < queueDelays.size(); j++)
                {
                    if (queueDelays[j] < 0.0001)
                    {
                        totalRecovery += timestamps[j] - tEnd;
                        recoveryCount++;
                        break;
                    }
                }
            }
        }
        if (recoveryCount > 0)
        {
            avgRecoveryTimeS = totalRecovery / recoveryCount;
        }
    }

    if (!fairnessIndices.empty())
    {
        avgFairness = std::accumulate(fairnessIndices.begin(), fairnessIndices.end(), 0.0) /
                      fairnessIndices.size();
    }
}

void
LgccSimMetrics::SaveToCsv(const std::string& filename) const
{
    std::ofstream out(filename);
    // Build header
    out << "time,send_rate,link_capacity,queue_delay,e2e_delay,fairness,blockage,carrying_capacity";
    int nFlows = perFlowRateVecs.empty() ? 0 : static_cast<int>(perFlowRateVecs.size());
    for (int f = 0; f < nFlows; f++)
    {
        out << ",flow" << f << "_rate";
    }
    if (!controlFlowDelays.empty())
    {
        out << ",control_flow_delay";
    }
    out << "\n";
    for (size_t i = 0; i < timestamps.size(); i++)
    {
        out << timestamps[i] << "," << (i < sendRates.size() ? sendRates[i] : 0) << ","
            << (i < linkCapacities.size() ? linkCapacities[i] : 0) << ","
            << (i < queueDelays.size() ? queueDelays[i] : 0) << ","
            << (i < e2eDelays.size() ? e2eDelays[i] : 0) << ","
            << (i < fairnessIndices.size() ? fairnessIndices[i] : 0) << ","
            << (i < blockageStates.size() ? blockageStates[i] : 1) << ","
            << (i < carryingCapacities.size() ? carryingCapacities[i] : 0);
        for (int f = 0; f < nFlows; f++)
        {
            out << "," << (i < perFlowRateVecs[f].size() ? perFlowRateVecs[f][i] : 0);
        }
        if (!controlFlowDelays.empty())
        {
            out << "," << (i < controlFlowDelays.size() ? controlFlowDelays[i] : 0);
        }
        out << "\n";
    }
}

// ============================================================
//  LgccSubthzHelper
// ============================================================

LgccSubthzHelper::LgccSubthzHelper()
{
}

std::vector<LgccLoopState>
LgccSubthzHelper::SetupLoops(const LgccSimConfig& cfg, uint8_t algId)
{
    int numLoops;
    if (cfg.topology == "single")
    {
        numLoops = 1;
    }
    else if (cfg.topology == "twohop")
    {
        numLoops = 2;
    }
    else
    {
        numLoops = 3;
    }

    std::vector<LgccLoopState> loops(numLoops);

    for (int i = 0; i < numLoops; i++)
    {
        if (cfg.topology == "single")
        {
            // Single hop: sub-THz
            loops[i].Initialize(i, true, cfg.numFlows, 0, cfg.bufferSizeBytes);
            auto params = (cfg.freqGhz > 200) ? SubThzChannelParams::Default220GHz()
                                              : SubThzChannelParams::Default140GHz();
            params.lambdaB = cfg.lambdaB;
            if (!cfg.useRis)
            {
                params.risElements = 0;
            }
            if (cfg.deterministicBlockage)
            {
                params.deterministicBlockage = true;
                params.blockageTimes = cfg.blockageTimes;
                params.blockageDurationS = cfg.blockageDurationS;
                params.blockageRampS = cfg.blockageRampS;
                params.blockedRateFraction = cfg.blockedRateFraction;
            }

            loops[i].channel = CreateObject<SubThzChannel>();
            loops[i].channel->Initialize(params, cfg.seed + i);
            loops[i].linkRateBps = loops[i].channel->GetLosCapacityBps();
            loops[i].propagationDelayS = cfg.subthzDelayMs / 1000.0;

            // Reinit senders with correct capacity
            for (auto& s : loops[i].senders)
            {
                s.Init(loops[i].linkRateBps);
            }
        }
        else if (cfg.topology == "twohop")
        {
            if (i == 0)
            {
                // Wired
                loops[i].Initialize(i,
                                    false,
                                    cfg.numFlows,
                                    cfg.wiredRateGbps * 1e9,
                                    cfg.bufferSizeBytes);
                loops[i].propagationDelayS = cfg.wiredDelayMs / 1000.0;
            }
            else
            {
                // Sub-THz
                loops[i].Initialize(i, true, cfg.numFlows, 0, cfg.bufferSizeBytes);
                auto params = (cfg.freqGhz > 200) ? SubThzChannelParams::Default220GHz()
                                                  : SubThzChannelParams::Default140GHz();
                params.lambdaB = cfg.lambdaB;
                if (!cfg.useRis)
                {
                    params.risElements = 0;
                }
                loops[i].channel = CreateObject<SubThzChannel>();
                loops[i].channel->Initialize(params, cfg.seed + i);
                loops[i].linkRateBps = loops[i].channel->GetLosCapacityBps();
                loops[i].propagationDelayS = cfg.subthzDelayMs / 1000.0;
                for (auto& s : loops[i].senders)
                {
                    s.Init(loops[i].linkRateBps);
                }
            }
        }
        else
        {
            // Multi-hop: wired -> 140 GHz -> 220 GHz
            if (i == 0)
            {
                loops[i].Initialize(i,
                                    false,
                                    cfg.numFlows,
                                    cfg.wiredRateGbps * 1e9,
                                    cfg.bufferSizeBytes);
                loops[i].propagationDelayS = cfg.wiredDelayMs / 1000.0;
            }
            else if (i == 1)
            {
                loops[i].Initialize(i, true, cfg.numFlows, 0, cfg.bufferSizeBytes);
                auto params = SubThzChannelParams::Default140GHz();
                params.lambdaB = cfg.lambdaB;
                if (!cfg.useRis)
                {
                    params.risElements = 0;
                }
                loops[i].channel = CreateObject<SubThzChannel>();
                loops[i].channel->Initialize(params, cfg.seed + i);
                loops[i].linkRateBps = loops[i].channel->GetLosCapacityBps();
                loops[i].propagationDelayS = cfg.subthzDelayMs / 1000.0;
                for (auto& s : loops[i].senders)
                {
                    s.Init(loops[i].linkRateBps);
                }
            }
            else
            {
                loops[i].Initialize(i, true, cfg.numFlows, 0, cfg.bufferSizeBytes);
                auto params = SubThzChannelParams::Default220GHz();
                params.lambdaB = cfg.lambdaB * 1.5;
                if (!cfg.useRis)
                {
                    params.risElements = 0;
                }
                loops[i].channel = CreateObject<SubThzChannel>();
                loops[i].channel->Initialize(params, cfg.seed + i + 100);
                loops[i].linkRateBps = loops[i].channel->GetLosCapacityBps();
                loops[i].propagationDelayS = cfg.subthzDelayMs / 1000.0;
                for (auto& s : loops[i].senders)
                {
                    s.Init(loops[i].linkRateBps);
                }
            }
        }

        loops[i].carryingCapacity = loops[i].linkRateBps;

        // Re-initialize predictor with the configured mode (heuristic vs GRU).
        // LgccLoopState::Initialize defaults to heuristic=true; override here
        // so that the "learned" mode uses GRU inference while "sensing" keeps
        // the heuristic path.
        if (loops[i].predictor)
        {
            loops[i].predictor->Initialize(cfg.predictorHeuristic, cfg.seed + i + 200);
            loops[i].predictor->SetSlopeMultiplier(cfg.slopeMultiplier);
            // Learned mode: replace random weights with the trained GRU. On
            // failure LoadWeights leaves the predictor in its initialized state.
            if (!cfg.predictorHeuristic && !cfg.gruWeightsPath.empty())
            {
                loops[i].predictor->LoadWeights(cfg.gruWeightsPath);
            }
        }

        // Persistence filter: require low pLos for N consecutive steps
        double dtS = cfg.dtMs / 1000.0;
        loops[i].persistenceSteps = (cfg.persistenceFilterMs > 0 && dtS > 0)
            ? static_cast<int>(std::round(cfg.persistenceFilterMs / cfg.dtMs))
            : 0;
        loops[i].lowPLosCount = 0;
    }

    return loops;
}

LgccSimMetrics
LgccSubthzHelper::RunFluidSimulation(const LgccSimConfig& cfg, uint8_t algId)
{
    // For comparison algorithms, delegate
    if (algId >= 3)
    {
        return RunComparisonFluid(cfg, algId);
    }

    CcAlgorithm alg = static_cast<CcAlgorithm>(algId);

    auto loops = SetupLoops(cfg, algId);

    // Initialize carrying-capacity delay lines.
    // In the split-proxy architecture, the carrying capacity k is computed at
    // the proxy and sent to the sender via the wired backhaul. The one-way
    // delay is wiredDelayMs. For wireless loops, this is the dominant delay.
    // For wired loops, use the local propagation delay.
    double dt = cfg.dtMs / 1000.0;
    for (auto& loop : loops)
    {
        double feedbackDelay;
        if (loop.isWireless)
        {
            // Carrying capacity: proxy → sender via wired path
            feedbackDelay = cfg.wiredDelayMs / 1000.0;
        }
        else
        {
            feedbackDelay = loop.propagationDelayS;
        }
        loop.InitDelayLine(feedbackDelay, dt);
    }

    Ptr<LgccRouter> router = CreateObject<LgccRouter>();
    router->SetLoops(loops);

    LgccSimMetrics metrics;
    metrics.algorithmName = CcAlgorithmName(algId);
    metrics.topologyName = cfg.topology;
    metrics.freqGhz = cfg.freqGhz;
    metrics.numFlows = cfg.numFlows;
    if (cfg.numFlows > 1)
    {
        metrics.perFlowRateVecs.resize(cfg.numFlows);
    }

    int totalSteps = static_cast<int>(cfg.durationS / dt);

    for (int step = 0; step < totalSteps; step++)
    {
        std::cerr << "step=" << step << "\r" << std::flush;
        double t = step * dt;

        // Advance channel state via fluid model
        int numLoops = static_cast<int>(loops.size());
        for (int i = 0; i < numLoops; i++)
        {
            if (loops[i].channel)
            {
                loops[i].channel->FluidStep(t, dt);
            }
        }

        auto result = router->RunStep(t, dt, alg, cfg.tauMs);

        // Record metrics (downsampled)
        if (step % 10 == 0)
        {
            metrics.timestamps.push_back(t);
            metrics.sendRates.push_back(result.aggregateRate);
            metrics.linkCapacities.push_back(result.linkCapacity);
            metrics.queueDelays.push_back(result.bottleneckDelay);
            metrics.e2eDelays.push_back(result.e2eDelay);

            // Carrying capacity (bottleneck loop)
            double ccap = 0;
            for (auto& loop : loops)
            {
                double lc = loop.carryingCapacity;
                if (ccap <= 0 || lc < ccap)
                {
                    ccap = lc;
                }
            }
            metrics.carryingCapacities.push_back(ccap);

            // Per-flow rates
            if (cfg.numFlows > 1)
            {
                for (int f = 0; f < cfg.numFlows; f++)
                {
                    metrics.perFlowRateVecs[f].push_back(
                        f < static_cast<int>(result.perFlowRates.size()) ? result.perFlowRates[f] : 0);
                }
            }

            // Jain's fairness index
            if (cfg.numFlows > 1)
            {
                double sum = 0, sumSq = 0;
                for (auto r : result.perFlowRates)
                {
                    sum += r;
                    sumSq += r * r;
                }
                double jfi = (sum * sum) / (cfg.numFlows * sumSq + 1e-10);
                metrics.fairnessIndices.push_back(jfi);
            }
            else
            {
                metrics.fairnessIndices.push_back(1.0);
            }

            metrics.blockageStates.push_back(result.anyBlocked ? 0 : 1);
        }
    }

    metrics.ComputeSummary();
    return metrics;
}

LgccSimMetrics
LgccSubthzHelper::RunComparisonFluid(const LgccSimConfig& cfg, uint8_t algId)
{
    // Set up topology with channel for capacity tracking
    auto loops = SetupLoops(cfg, algId);

    LgccSimMetrics metrics;
    metrics.algorithmName = CcAlgorithmName(algId);
    metrics.topologyName = cfg.topology;
    metrics.freqGhz = cfg.freqGhz;
    metrics.numFlows = cfg.numFlows;

    int numLoops = static_cast<int>(loops.size());
    double dt = cfg.dtMs / 1000.0;
    int totalSteps = static_cast<int>(cfg.durationS / dt);

    // End-to-end feedback RTT for the proxy-less comparison senders. Unlike LGCC,
    // which closes a local sub-RTT control loop at the split proxy, the end-to-end
    // baselines (CUBIC, BBR, ABC, Sprout) only sense bottleneck congestion after a
    // full round trip over the wired backhaul plus the wireless hop(s). This is the
    // architectural distinction the split-proxy design exploits, so the baselines
    // must pay the full e2e RTT rather than the local loop RTT.
    double e2eOneWayS = cfg.wiredDelayMs / 1000.0;
    for (int j = 0; j < numLoops; j++)
    {
        if (loops[j].isWireless)
        {
            e2eOneWayS += loops[j].propagationDelayS;
        }
    }
    double e2eRttS = 2.0 * e2eOneWayS;

    // Initialize comparison senders per loop (all clocked by the e2e RTT)
    std::vector<std::vector<ComparisonFlowState>> compFlows(numLoops);
    for (int i = 0; i < numLoops; i++)
    {
        compFlows[i].resize(cfg.numFlows);
        for (int f = 0; f < cfg.numFlows; f++)
        {
            compFlows[i][f].abc.Init(loops[i].linkRateBps * e2eRttS / (cfg.mssBytes * 8.0),
                                     cfg.mssBytes,
                                     e2eRttS);
            compFlows[i][f].bbr.Init(loops[i].linkRateBps, e2eRttS, cfg.mssBytes);
            compFlows[i][f].cubic.Init(cfg.mssBytes, e2eRttS);
            compFlows[i][f].sprout.Init(loops[i].linkRateBps, e2eRttS);
        }
    }

    // Delay lines for the comparison senders: bottleneck capacity AND queue
    // occupancy are both seen by the end-to-end sender only after the e2e RTT.
    std::vector<std::vector<double>> compCapHistory(numLoops);
    std::vector<std::vector<double>> compQueueHistory(numLoops);
    std::vector<int> compDelayLen(numLoops, 1);
    std::vector<int> compDelayHead(numLoops, 0);
    for (int i = 0; i < numLoops; i++)
    {
        compDelayLen[i] = std::max(1, static_cast<int>(std::round(e2eRttS / dt)));
        compCapHistory[i].resize(compDelayLen[i], loops[i].linkRateBps);
        compQueueHistory[i].resize(compDelayLen[i], 0.0);
    }

    for (int step = 0; step < totalSteps; step++)
    {
        double t = step * dt;

        // Advance ns-3 simulator for channel events
        for (int i = 0; i < numLoops; i++)
        {
            if (loops[i].channel)
            {
                loops[i].channel->FluidStep(t, dt);
            }
        }

        double aggregateRate = 0;
        double bottleneckDelay = 0;
        double e2eDelay = 0;
        std::vector<double> perFlowRates(cfg.numFlows, 0);
        bool anyBlocked = false;

        for (int i = 0; i < numLoops; i++)
        {
            double linkCap;
            if (loops[i].isWireless && loops[i].channel)
            {
                linkCap = loops[i].channel->GetCurrentCapacityBps();
                if (loops[i].channel->GetLinkState() == SubThzLinkState::BLOCKED)
                {
                    anyBlocked = true;
                }
            }
            else
            {
                linkCap = loops[i].linkRateBps;
            }

            // Delayed capacity and queue occupancy: the end-to-end sender only
            // learns of bottleneck capacity loss and queue buildup a full e2e RTT
            // later. Both are read from the ring buffer before being overwritten
            // with the current value.
            double delayedCap = compCapHistory[i][compDelayHead[i]];
            double delayedQueueBytes = compQueueHistory[i][compDelayHead[i]];
            compCapHistory[i][compDelayHead[i]] = linkCap;
            compQueueHistory[i][compDelayHead[i]] = loops[i].queue->GetCurrentBytes();
            compDelayHead[i] = (compDelayHead[i] + 1) % compDelayLen[i];

            // Congestion is sensed only through the RTT-delayed queue occupancy.
            bool queueHigh = (delayedQueueBytes > cfg.bufferSizeBytes * 0.5);

            double totalSendRate = 0;
            for (int f = 0; f < cfg.numFlows; f++)
            {
                double flowRate = 0;

                switch (algId)
                {
                case 3: { // ABC
                    bool accelerate =
                        (delayedQueueBytes < cfg.bufferSizeBytes * 0.1);
                    if (queueHigh)
                    {
                        // Queue-based loss-equivalent: hard-reset cwnd
                        compFlows[i][f].abc.cwnd = compFlows[i][f].abc.cwndMin;
                        accelerate = false;
                    }
                    // Number of MSS-sized ACKs that actually arrive in this step at
                    // the current delivered rate (was mis-computed as dt/rtt, which
                    // floored to 1 and crippled the ramp at the e2e RTT).
                    double abcDelivered =
                        std::min(compFlows[i][f].abc.GetRate(), linkCap);
                    int acksPerStep = std::max(
                        1,
                        std::min(100000,
                                 static_cast<int>(std::round(
                                     abcDelivered * dt / (cfg.mssBytes * 8.0)))));
                    for (int a = 0; a < acksPerStep; a++)
                    {
                        compFlows[i][f].abc.OnAck(accelerate);
                    }
                    compFlows[i][f].abc.rtt =
                        e2eRttS + loops[i].queue->GetQueuingDelay(linkCap);
                    flowRate = compFlows[i][f].abc.GetRate();
                    break;
                }
                case 4: { // BBR-like fluid approximation
                    // BBR measures bandwidth from delivered data; use delayed capacity
                    double measuredBw = delayedCap / std::max(1, cfg.numFlows);
                    double measuredRtt =
                        e2eRttS + loops[i].queue->GetQueuingDelay(linkCap);
                    compFlows[i][f].bbr.Update(measuredBw, measuredRtt);
                    flowRate = compFlows[i][f].bbr.GetRate();
                    break;
                }
                case 5: { // CUBIC
                    // A congestion event triggers at most one multiplicative
                    // decrease per RTT; otherwise a queue held above threshold
                    // for many 0.1-ms steps would apply beta repeatedly and
                    // collapse cwnd. Between reductions the sender keeps growing.
                    bool cubicLoss =
                        queueHigh ||
                        loops[i].queue->GetCurrentBytes() > cfg.bufferSizeBytes * 0.95;
                    double sinceLoss = t - compFlows[i][f].cubic.lastLossTime;
                    if (cubicLoss && sinceLoss > compFlows[i][f].cubic.rtt)
                    {
                        compFlows[i][f].cubic.OnLoss(t);
                    }
                    else
                    {
                        compFlows[i][f].cubic.OnAck(t);
                    }
                    compFlows[i][f].cubic.rtt =
                        e2eRttS + loops[i].queue->GetQueuingDelay(linkCap);
                    flowRate = compFlows[i][f].cubic.GetRate();
                    break;
                }
                case 6: { // Sprout-like (stochastic-forecast, delay-conservative)
                    compFlows[i][f].sprout.Update(delayedCap / std::max(1, cfg.numFlows));
                    compFlows[i][f].sprout.rtt =
                        e2eRttS + loops[i].queue->GetQueuingDelay(linkCap);
                    flowRate = compFlows[i][f].sprout.GetRate();
                    break;
                }
                }

                // Sender rate not clamped to real-time linkCap; queue handles excess
                flowRate = std::max(0.0, std::min(flowRate, loops[i].linkRateBps));
                totalSendRate += flowRate;
                // Track bottleneck: per-flow rate is min across all loops
                if (i == 0)
                {
                    perFlowRates[f] = flowRate;
                }
                else
                {
                    perFlowRates[f] = std::min(perFlowRates[f], flowRate);
                }
            }

            // Queue dynamics (clamp arrivals to LoS rate, matching LGCC path)
            double arrivingBytes = std::min(totalSendRate, loops[i].linkRateBps) * dt / 8.0;
            double serviceBytes = linkCap * dt / 8.0;
            if (arrivingBytes > serviceBytes)
            {
                loops[i].queue->Enqueue(arrivingBytes - serviceBytes, linkCap);
            }
            else
            {
                loops[i].queue->Dequeue(serviceBytes - arrivingBytes);
            }

            double qDelay = loops[i].queue->GetQueuingDelay(linkCap);
            e2eDelay += qDelay + loops[i].propagationDelayS;
            bottleneckDelay = std::max(bottleneckDelay, qDelay);
        }

        for (int f = 0; f < cfg.numFlows; f++)
        {
            aggregateRate += perFlowRates[f];
        }

        // Record
        if (step % 10 == 0)
        {
            metrics.timestamps.push_back(t);

            // Bottleneck capacity (minimum across all loops)
            double refCap = std::numeric_limits<double>::max();
            for (auto& loop : loops)
            {
                double cap = loop.isWireless && loop.channel ? loop.channel->GetCurrentCapacityBps()
                                                             : loop.linkRateBps;
                refCap = std::min(refCap, cap);
            }

            // Goodput: physical link cannot deliver more than its capacity
            metrics.sendRates.push_back(std::min(aggregateRate, refCap));
            metrics.linkCapacities.push_back(refCap);
            metrics.queueDelays.push_back(bottleneckDelay);
            metrics.e2eDelays.push_back(e2eDelay);

            if (cfg.numFlows > 1)
            {
                double sum = 0, sumSq = 0;
                for (auto r : perFlowRates)
                {
                    sum += r;
                    sumSq += r * r;
                }
                metrics.fairnessIndices.push_back((sum * sum) / (cfg.numFlows * sumSq + 1e-10));
            }
            else
            {
                metrics.fairnessIndices.push_back(1.0);
            }
            metrics.blockageStates.push_back(anyBlocked ? 0 : 1);
        }
    }

    metrics.ComputeSummary();
    return metrics;
}

std::vector<LgccSimMetrics>
LgccSubthzHelper::RunAllAlgorithms(const LgccSimConfig& cfg)
{
    std::vector<LgccSimMetrics> results;

    // Paper baselines: Predictive LGCC, Reactive LGCC, ABC, BBR-like, CUBIC, Sprout
    // algId: 0=LGCC-P, 1=LGCC-R, 3=ABC, 4=BBR-like, 5=CUBIC, 6=Sprout
    for (uint8_t algId : {0, 1, 3, 4, 5, 6})
    {
        std::cout << "Running " << CcAlgorithmName(algId) << "... " << std::flush;

        // Each algorithm run needs a fresh simulator state
        Simulator::Destroy();

        auto m = RunFluidSimulation(cfg, algId);
        results.push_back(m);

        std::cout << "done. (Throughput: " << std::fixed << std::setprecision(1)
                  << m.avgThroughput / 1e9 << " Gbps, "
                  << "P99: " << m.delayP99 * 1000 << " ms)\n";
    }

    return results;
}

// ---- Packet-Level Setup ----

NodeContainer
LgccSubthzHelper::SetupPacketSimulation(const LgccSimConfig& cfg)
{
    int numNodes;
    if (cfg.topology == "single")
    {
        numNodes = 2;
    }
    else if (cfg.topology == "twohop")
    {
        numNodes = 3;
    }
    else
    {
        numNodes = 4;
    }

    NodeContainer nodes;
    nodes.Create(numNodes);

    InternetStackHelper internet;
    internet.Install(nodes);

    Ipv4AddressHelper address;

    if (cfg.topology == "single")
    {
        // Source -> sub-THz -> Dest
        auto params = (cfg.freqGhz > 200) ? SubThzChannelParams::Default220GHz()
                                          : SubThzChannelParams::Default140GHz();
        params.lambdaB = cfg.lambdaB;
        if (!cfg.useRis)
        {
            params.risElements = 0;
        }

        auto devices = CreateSubThzLink(nodes.Get(0), nodes.Get(1), params, cfg.seed);
        address.SetBase("10.1.1.0", "255.255.255.0");
        address.Assign(devices);
    }
    else if (cfg.topology == "twohop")
    {
        // Source -- wired -- Proxy -- sub-THz -- Dest
        PointToPointHelper p2p;
        p2p.SetDeviceAttribute("DataRate",
                               StringValue(std::to_string((int)cfg.wiredRateGbps) + "Gbps"));
        p2p.SetChannelAttribute("Delay", StringValue(std::to_string(cfg.wiredDelayMs) + "ms"));

        auto d1 = p2p.Install(nodes.Get(0), nodes.Get(1));
        address.SetBase("10.1.1.0", "255.255.255.0");
        address.Assign(d1);

        auto params = (cfg.freqGhz > 200) ? SubThzChannelParams::Default220GHz()
                                          : SubThzChannelParams::Default140GHz();
        params.lambdaB = cfg.lambdaB;
        if (!cfg.useRis)
        {
            params.risElements = 0;
        }

        auto d2 = CreateSubThzLink(nodes.Get(1), nodes.Get(2), params, cfg.seed + 1);
        address.SetBase("10.1.2.0", "255.255.255.0");
        address.Assign(d2);
    }
    else
    {
        // Source -- wired -- P1 -- 140GHz -- P2 -- 220GHz -- Dest
        PointToPointHelper p2p;
        p2p.SetDeviceAttribute("DataRate",
                               StringValue(std::to_string((int)cfg.wiredRateGbps) + "Gbps"));
        p2p.SetChannelAttribute("Delay", StringValue(std::to_string(cfg.wiredDelayMs) + "ms"));

        auto d1 = p2p.Install(nodes.Get(0), nodes.Get(1));
        address.SetBase("10.1.1.0", "255.255.255.0");
        address.Assign(d1);

        auto params140 = SubThzChannelParams::Default140GHz();
        params140.lambdaB = cfg.lambdaB;
        if (!cfg.useRis)
        {
            params140.risElements = 0;
        }
        auto d2 = CreateSubThzLink(nodes.Get(1), nodes.Get(2), params140, cfg.seed + 1);
        address.SetBase("10.1.2.0", "255.255.255.0");
        address.Assign(d2);

        auto params220 = SubThzChannelParams::Default220GHz();
        params220.lambdaB = cfg.lambdaB * 1.5;
        if (!cfg.useRis)
        {
            params220.risElements = 0;
        }
        auto d3 = CreateSubThzLink(nodes.Get(2), nodes.Get(3), params220, cfg.seed + 2);
        address.SetBase("10.1.3.0", "255.255.255.0");
        address.Assign(d3);
    }

    return nodes;
}

NetDeviceContainer
LgccSubthzHelper::CreateSubThzLink(Ptr<Node> a,
                                   Ptr<Node> b,
                                   const SubThzChannelParams& params,
                                   uint64_t seed)
{
    auto channel = CreateObject<SubThzChannel>();
    channel->Initialize(params, seed);

    auto devA = CreateObject<SubThzNetDevice>();
    auto devB = CreateObject<SubThzNetDevice>();

    devA->SetAddress(Mac48Address::Allocate());
    devB->SetAddress(Mac48Address::Allocate());

    devA->SetChannel(channel);
    devB->SetChannel(channel);

    a->AddDevice(devA);
    b->AddDevice(devB);

    devA->SetNode(a);
    devB->SetNode(b);

    NetDeviceContainer devices;
    devices.Add(devA);
    devices.Add(devB);

    return devices;
}

void
LgccSubthzHelper::InstallLgccApplications(NodeContainer nodes,
                                          const LgccSimConfig& cfg,
                                          CcAlgorithm alg)
{
    // Install sender on first node, receiver on last
    auto sender = CreateObject<LgccSenderApp>();
    sender->SetCcAlgorithm(alg);
    sender->SetPredictionHorizon(cfg.tauMs);
    sender->SetRemote(InetSocketAddress(Ipv4Address("10.1.1.2"), 9), 9);
    sender->SetFlowId(0);
    sender->SetNumFlows(cfg.numFlows);
    sender->SetLoopId(0);

    nodes.Get(0)->AddApplication(sender);
    sender->SetStartTime(Seconds(0.0));
    sender->SetStopTime(Seconds(cfg.durationS));

    auto receiver = CreateObject<LgccReceiverApp>();
    receiver->SetPort(9);
    nodes.Get(nodes.GetN() - 1)->AddApplication(receiver);
    receiver->SetStartTime(Seconds(0.0));
    receiver->SetStopTime(Seconds(cfg.durationS));
}

// ---- Output Helpers ----

void
LgccSubthzHelper::PrintSummaryTable(const std::vector<LgccSimMetrics>& results)
{
    std::cout << "\n" << std::string(100, '=') << "\n";
    std::cout << "  SIMULATION RESULTS SUMMARY\n";
    std::cout << std::string(100, '=') << "\n\n";

    std::cout << std::left << std::setw(12) << "Algorithm" << std::right << std::setw(14)
              << "Throughput" << std::setw(14) << "Util (%)" << std::setw(14) << "QDelay P50"
              << std::setw(14) << "QDelay P99" << std::setw(14) << "E2E P50" << std::setw(14)
              << "Fairness" << std::setw(12) << "Topology"
              << "\n";
    std::cout << std::string(108, '-') << "\n";

    for (const auto& m : results)
    {
        auto fmtRate = [](double r) -> std::string {
            if (r >= 1e9)
            {
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(1) << r / 1e9 << " Gbps";
                return oss.str();
            }
            if (r >= 1e6)
            {
                return std::to_string((int)(r / 1e6)) + " Mbps";
            }
            return std::to_string((int)(r / 1e3)) + " Kbps";
        };
        auto fmtDelay = [](double d) -> std::string {
            if (d >= 1e-3)
            {
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(2) << d * 1e3 << " ms";
                return oss.str();
            }
            if (d >= 1e-6)
            {
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(1) << d * 1e6 << " us";
                return oss.str();
            }
            return "0";
        };

        std::cout << std::left << std::setw(12) << m.algorithmName << std::right << std::setw(14)
                  << fmtRate(m.avgThroughput) << std::setw(14) << std::fixed << std::setprecision(1)
                  << m.utilization << std::setw(14) << fmtDelay(m.qDelayP50) << std::setw(14)
                  << fmtDelay(m.qDelayP99) << std::setw(14) << fmtDelay(m.delayP50) << std::setw(14)
                  << std::fixed << std::setprecision(4) << m.avgFairness << std::setw(12)
                  << m.topologyName << "\n";
    }
    std::cout << "\n";
}

void
LgccSubthzHelper::SaveLatexTable(const std::vector<LgccSimMetrics>& results,
                                 const std::string& filename)
{
    std::ofstream out(filename);
    out << "\\begin{table}[t]\n";
    out << "\\caption{Simulation Results Summary}\n";
    out << "\\label{tab:results}\n";
    out << "\\centering\\small\n";
    out << "\\begin{tabular}{@{}lccccc@{}}\n";
    out << "\\toprule\n";
    out << "\\textbf{Algorithm} & \\textbf{Throughput} & \\textbf{Util.} & "
        << "\\textbf{P50 Delay} & \\textbf{P99 Delay} & \\textbf{JFI} \\\\\n";
    out << "\\midrule\n";

    for (const auto& m : results)
    {
        out << m.algorithmName << " & " << std::fixed << std::setprecision(1)
            << m.avgThroughput / 1e9 << "\\,Gbps & " << std::setprecision(1) << m.utilization
            << "\\% & " << std::setprecision(2) << m.delayP50 * 1e3 << "\\,ms & "
            << std::setprecision(2) << m.delayP99 * 1e3 << "\\,ms & " << std::setprecision(4)
            << m.avgFairness << " \\\\\n";
    }

    out << "\\bottomrule\n";
    out << "\\end{tabular}\n";
    out << "\\end{table}\n";
}

} // namespace ns3
