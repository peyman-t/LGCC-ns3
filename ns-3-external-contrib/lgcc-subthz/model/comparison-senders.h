// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * comparison-senders.h
 *
 * Comparison congestion control algorithms:
 * - ABC (Accel-Brake Control)
 * - BBR-like model
 * - CUBIC
 *
 * Simplified implementations for simulation comparison.
 */

#ifndef COMPARISON_SENDERS_H
#define COMPARISON_SENDERS_H

#include "ns3/object.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace ns3 {

// ============================================================
//  Algorithm Name Utility
// ============================================================
inline std::string
CcAlgorithmName (uint8_t alg)
{
    switch (alg)
    {
    case 0: return "LGCC-P";
    case 1: return "LGCC-R";
    case 2: return "Oracle";
    case 3: return "ABC";
    case 4: return "BBR";
    case 5: return "CUBIC";
    case 6: return "Sprout";
    default: return "Unknown";
    }
}

// ============================================================
//  ABC Sender (Simplified Accel-Brake Control)
// ============================================================
struct AbcSender
{
    double cwnd;
    double cwndMin;
    double mss;
    double rtt;
    double delta;
    double targetDelayMs;

    void Init (double initialCwnd, double segmentSize, double baseRtt);
    void OnAck (bool accelerate);
    double GetRate () const;
};

// ============================================================
//  BBR Sender (simplified fluid approximation)
// ============================================================
struct BbrSender
{
    double btlBw;
    double rtProp;
    double pacingRate;
    double cwnd;
    double mss;
    int roundCount;

    enum Phase { Startup, Drain, ProbeBW, ProbeRTT };
    Phase phase;
    double pacingGain;

    void Init (double initialBw, double initialRtt, double segmentSize);
    void Update (double measuredBw, double measuredRtt);
    double GetRate () const;
};

// ============================================================
//  CUBIC Sender (Simplified)
// ============================================================
struct CubicSender
{
    double cwnd;
    double cwndMax;
    double mss;
    double rtt;
    double ssthresh;
    double tEpoch;
    double C;
    double beta;
    double lastLossTime; // for once-per-RTT congestion-event rate limiting

    void Init (double segmentSize, double initialRtt);
    void OnAck (double elapsedTime);
    void OnLoss (double now);
    double GetRate () const;
};

// ============================================================
//  Sprout-like Sender (stochastic-forecast, delay-conservative)
// ============================================================
//  Fluid approximation of Sprout's principle: forecast the near-future
//  service from the observed (delayed) service process and send at a
//  conservative lower-confidence rate, trading throughput for bounded queue.
struct SproutSender
{
    double mu;     // EWMA mean of observed service (bps)
    double sigma;  // EWMA mean-absolute deviation of observed service (bps)
    double rtt;
    double kappa;  // conservativeness (lower-confidence multiplier)
    double alpha;  // EWMA factor

    void Init (double initialBw, double baseRtt);
    void Update (double observedService);
    double GetRate () const;
};

// ============================================================
//  ComparisonSimulator: Runs comparison algorithms in fluid model
// ============================================================
struct ComparisonFlowState
{
    AbcSender abc;
    BbrSender bbr;
    CubicSender cubic;
    SproutSender sprout;
};

} // namespace ns3

#endif // COMPARISON_SENDERS_H
