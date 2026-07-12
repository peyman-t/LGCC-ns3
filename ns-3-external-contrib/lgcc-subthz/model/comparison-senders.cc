// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * comparison-senders.cc
 */

#include "comparison-senders.h"

namespace ns3 {

// ============================================================
//  ABC Sender
// ============================================================

void
AbcSender::Init (double initialCwnd, double segmentSize, double baseRtt)
{
    cwnd = initialCwnd;
    cwndMin = 2.0;
    mss = segmentSize;
    rtt = baseRtt;
    delta = baseRtt * 2.0 / 3.0;
    targetDelayMs = 1.0;
}

void
AbcSender::OnAck (bool accelerate)
{
    if (accelerate)
    {
        cwnd += 1.0 + 1.0 / cwnd;
    }
    else
    {
        cwnd += -1.0 + 1.0 / cwnd;
    }
    cwnd = std::max (cwndMin, cwnd);
}

double
AbcSender::GetRate () const
{
    return (cwnd * mss * 8.0) / rtt;
}

// ============================================================
//  BBR Sender
// ============================================================

void
BbrSender::Init (double initialBw, double initialRtt, double segmentSize)
{
    btlBw = initialBw;
    rtProp = initialRtt;
    pacingRate = initialBw;
    cwnd = initialBw * initialRtt / (segmentSize * 8.0);
    mss = segmentSize;
    roundCount = 0;
    phase = Startup;
    pacingGain = 2.885;
}

void
BbrSender::Update (double measuredBw, double measuredRtt)
{
    btlBw = std::max (btlBw * 0.99, measuredBw);
    rtProp = std::min (rtProp, measuredRtt);

    switch (phase)
    {
    case Startup:
        pacingGain = 2.885;
        if (measuredBw < btlBw * 1.25)
        {
            phase = Drain;
            roundCount = 0;
        }
        break;
    case Drain:
        pacingGain = 0.35;
        if (++roundCount > 1)
        {
            phase = ProbeBW;
            roundCount = 0;
        }
        break;
    case ProbeBW: {
        int cycle = roundCount % 8;
        double gains[] = {1.25, 0.75, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
        pacingGain = gains[cycle];
        roundCount++;
        break;
    }
    case ProbeRTT:
        pacingGain = 1.0;
        cwnd = 4;
        break;
    }
    pacingRate = btlBw * pacingGain;
}

double
BbrSender::GetRate () const
{
    return pacingRate;
}

// ============================================================
//  CUBIC Sender
// ============================================================

void
CubicSender::Init (double segmentSize, double initialRtt)
{
    cwnd = 10.0;
    cwndMax = 10.0;
    mss = segmentSize;
    rtt = initialRtt;
    ssthresh = 1e9;
    tEpoch = 0;
    C = 0.4;
    beta = 0.7;
    lastLossTime = -1e9;
}

void
CubicSender::OnAck (double elapsedTime)
{
    if (cwnd < ssthresh)
    {
        cwnd += 1.0; // Slow start
    }
    else
    {
        double K = std::cbrt (cwndMax * (1.0 - beta) / C);
        double t = elapsedTime - tEpoch;
        double wCubic = C * std::pow (t - K, 3) + cwndMax;
        cwnd = std::max (cwnd, wCubic);
    }
}

void
CubicSender::OnLoss (double now)
{
    cwndMax = cwnd;
    ssthresh = cwnd * beta;
    cwnd = cwnd * beta;
    cwnd = std::max (cwnd, 2.0);
    // Reset the cubic epoch to the loss instant so that the concave/convex
    // growth W(t)=C*(t-K)^3+cwndMax is measured from *this* loss, not from
    // absolute t=0. Without this reset the cubic term used absolute sim time,
    // which suppressed recovery between successive blockage-induced losses.
    tEpoch = now;
    lastLossTime = now;
}

double
CubicSender::GetRate () const
{
    return (cwnd * mss * 8.0) / rtt;
}

// ============================================================
//  Sprout-like Sender
// ============================================================

void
SproutSender::Init (double initialBw, double baseRtt)
{
    mu = initialBw;
    sigma = 0.1 * initialBw;
    rtt = baseRtt;
    kappa = 1.0;   // ~1 mean-abs-deviation below the mean
    alpha = 0.1;
}

void
SproutSender::Update (double observedService)
{
    double prevMu = mu;
    mu = (1.0 - alpha) * mu + alpha * observedService;
    sigma = (1.0 - alpha) * sigma + alpha * std::abs (observedService - prevMu);
}

double
SproutSender::GetRate () const
{
    // Conservative lower-confidence forecast: keeps the queue bounded by
    // sending below the expected service when the service is uncertain.
    return std::max (0.0, mu - kappa * sigma);
}

} // namespace ns3
