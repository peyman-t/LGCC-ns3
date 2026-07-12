// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * lgcc-proxy-queue-disc.h
 *
 * Per-flow, load-based ECN marking queue disc for packet-level LGCC.
 *
 * Faithful packet-level reproduction of the marking performed by the
 * OMNeT++ LGCC proxy (TCPRelayApp::getMarkingProb()).  Unlike RED/DCTCP,
 * the *primary* mark probability is NOT a function of queue length: it is
 * derived from each flow's target share w of the bottleneck, so that the
 * LGCC dual fixed point x* = k * (1-p)^(log phi1 / log phi2) lands exactly
 * at x* = k * w with a near-empty queue.  A secondary queue-overflow term
 * provides protection against transient overshoot (e.g. blockage onset).
 *
 * Key consequences vs. the old packet runner:
 *   - flows are NOT aggregated and the carrying capacity k is NOT divided
 *     by the flow count; every flow reads the full (predicted) link
 *     capacity as k and converges to its fair share purely through its own
 *     per-flow ECN feedback measured at this queue;
 *   - the equal-share signal is emergent (each flow controls itself from
 *     the marks it receives), and the active-flow count is measured here,
 *     so staggered starts / flow churn are handled correctly.
 *
 * With equal weights and N active flows the per-flow mark probability is
 *   p = 1 - (1/N)^(log phi2 / log phi1)
 * which drives each flow to k/N.  Weighted (unequal) shares are supported
 * by configuring per-flow weights.
 */

#ifndef LGCC_PROXY_QUEUE_DISC_H
#define LGCC_PROXY_QUEUE_DISC_H

#include "ns3/nstime.h"
#include "ns3/queue-disc.h"
#include "ns3/random-variable-stream.h"

#include <unordered_map>

namespace ns3
{

/**
 * @ingroup traffic-control
 * @brief Per-flow load-based ECN marking queue disc (LGCC proxy marking).
 */
class LgccProxyQueueDisc : public QueueDisc
{
  public:
    static TypeId GetTypeId();

    LgccProxyQueueDisc();
    ~LgccProxyQueueDisc() override;

    // Reason strings for the trace sources
    static constexpr const char* LIMIT_EXCEEDED_DROP = "Queue disc limit exceeded";
    static constexpr const char* LOAD_MARK = "LGCC per-flow load mark";

    int64_t AssignStreams(int64_t stream);

  private:
    bool DoEnqueue(Ptr<QueueDiscItem> item) override;
    Ptr<QueueDiscItem> DoDequeue() override;
    Ptr<const QueueDiscItem> DoPeek() override;
    bool CheckConfig() override;
    void InitializeParams() override;

    /** Number of flows seen within ActiveFlowTimeout of now (prunes stale). */
    uint32_t CountActiveFlows(uint32_t currentFlow);

    // --- Marking parameters (mirror TCPRelayApp::getMarkingProb) ---
    double m_phi1;             //!< LGC base phi_1
    double m_phi2;             //!< Deflation base phi_2
    double m_markThreshBytes;  //!< Queue bytes above which the overflow term kicks in
    double m_queueTermScale;   //!< Denominator scale of the overflow term (OMNeT++: 10)
    Time m_activeFlowTimeout;  //!< A flow is "active" if seen within this window
    bool m_deterministicMarking; //!< Diagnostic: exact periodic marks instead of Bernoulli

    // --- Per-flow bookkeeping ---
    std::unordered_map<uint32_t, Time> m_flowLastSeen; //!< flow hash -> last enqueue time
    std::unordered_map<uint32_t, double> m_markAccumulator; //!< per-flow periodic-mark phase

    Ptr<UniformRandomVariable> m_uv; //!< for probabilistic marking
};

} // namespace ns3

#endif // LGCC_PROXY_QUEUE_DISC_H
