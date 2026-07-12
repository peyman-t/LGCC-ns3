// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * lgcc-proxy-queue-disc.cc
 *
 * Per-flow load-based ECN marking queue disc (LGCC proxy marking).
 * Blueprint: OMNeT++ TCPRelayApp::getMarkingProb().
 */

#include "lgcc-proxy-queue-disc.h"

#include "ns3/boolean.h"
#include "ns3/double.h"
#include "ns3/drop-tail-queue.h"
#include "ns3/log.h"
#include "ns3/object-factory.h"
#include "ns3/simulator.h"
#include "ns3/uinteger.h"

#include <algorithm>
#include <cmath>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("LgccProxyQueueDisc");
NS_OBJECT_ENSURE_REGISTERED(LgccProxyQueueDisc);

TypeId
LgccProxyQueueDisc::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::LgccProxyQueueDisc")
            .SetParent<QueueDisc>()
            .SetGroupName("LgccSubthz")
            .AddConstructor<LgccProxyQueueDisc>()
            .AddAttribute("MaxSize",
                          "The max queue size",
                          QueueSizeValue(QueueSize("500p")),
                          MakeQueueSizeAccessor(&QueueDisc::SetMaxSize, &QueueDisc::GetMaxSize),
                          MakeQueueSizeChecker())
            .AddAttribute("Phi1",
                          "LGC base phi_1 (must match the senders' Phi1)",
                          DoubleValue(10.0),
                          MakeDoubleAccessor(&LgccProxyQueueDisc::m_phi1),
                          MakeDoubleChecker<double>(1.01))
            .AddAttribute("Phi2",
                          "Deflation base phi_2 (must match the senders' Phi2)",
                          DoubleValue(10.0),
                          MakeDoubleAccessor(&LgccProxyQueueDisc::m_phi2),
                          MakeDoubleChecker<double>(1.01))
            .AddAttribute("MarkThresholdBytes",
                          "Queue occupancy (bytes) above which the overflow mark term applies",
                          DoubleValue(40000.0),
                          MakeDoubleAccessor(&LgccProxyQueueDisc::m_markThreshBytes),
                          MakeDoubleChecker<double>(0))
            .AddAttribute("QueueTermScale",
                          "Denominator scale of the queue-overflow mark term (OMNeT++ uses 10)",
                          DoubleValue(10.0),
                          MakeDoubleAccessor(&LgccProxyQueueDisc::m_queueTermScale),
                          MakeDoubleChecker<double>(1.0))
            .AddAttribute("ActiveFlowTimeout",
                          "A flow counts as active if it enqueued within this window",
                          TimeValue(MilliSeconds(50)),
                          MakeTimeAccessor(&LgccProxyQueueDisc::m_activeFlowTimeout),
                          MakeTimeChecker())
            .AddAttribute("DeterministicMarking",
                          "Diagnostic only: replace Bernoulli draws by a per-flow "
                          "accumulator that emits the same long-run mark fraction",
                          BooleanValue(false),
                          MakeBooleanAccessor(&LgccProxyQueueDisc::m_deterministicMarking),
                          MakeBooleanChecker());
    return tid;
}

LgccProxyQueueDisc::LgccProxyQueueDisc()
    : QueueDisc(QueueDiscSizePolicy::SINGLE_INTERNAL_QUEUE),
      m_phi1(10.0),
      m_phi2(10.0),
      m_markThreshBytes(40000.0),
      m_queueTermScale(10.0),
      m_activeFlowTimeout(MilliSeconds(50)),
      m_deterministicMarking(false)
{
    NS_LOG_FUNCTION(this);
    m_uv = CreateObject<UniformRandomVariable>();
}

LgccProxyQueueDisc::~LgccProxyQueueDisc()
{
    NS_LOG_FUNCTION(this);
}

int64_t
LgccProxyQueueDisc::AssignStreams(int64_t stream)
{
    m_uv->SetStream(stream);
    return 1;
}

uint32_t
LgccProxyQueueDisc::CountActiveFlows(uint32_t currentFlow)
{
    Time now = Simulator::Now();
    m_flowLastSeen[currentFlow] = now;

    uint32_t active = 0;
    for (auto it = m_flowLastSeen.begin(); it != m_flowLastSeen.end();)
    {
        if (now - it->second > m_activeFlowTimeout)
        {
            it = m_flowLastSeen.erase(it);
        }
        else
        {
            ++active;
            ++it;
        }
    }
    return std::max(1u, active);
}

bool
LgccProxyQueueDisc::DoEnqueue(Ptr<QueueDiscItem> item)
{
    NS_LOG_FUNCTION(this << item);

    // --- Per-flow load-based mark probability (TCPRelayApp::getMarkingProb) ---
    // Primary term: derived from this flow's target share w = 1/N (equal
    // weights), so the LGCC fixed point x* = k*(1-p)^(log phi1/log phi2)
    // lands at x* = k*w with a near-empty queue.  No aggregation, no k/N.
    uint32_t flowHash = item->Hash();
    uint32_t nActive = CountActiveFlows(flowHash);
    double w = 1.0 / static_cast<double>(nActive);

    double mp = 1.0 - std::pow(w, std::log(m_phi2) / std::log(m_phi1));

    // Secondary term: queue-overflow protection (transient overshoot, e.g.
    // at blockage onset before the predictor reacts).
    double qBytes = static_cast<double>(GetInternalQueue(0)->GetNBytes());
    if (qBytes > m_markThreshBytes)
    {
        mp += (qBytes - m_markThreshBytes) / (m_queueTermScale * m_markThreshBytes);
    }

    mp = std::max(0.0, std::min(1.0, mp));

    // --- Buffer limit (tail drop) ---
    if (GetCurrentSize() + item > GetMaxSize())
    {
        NS_LOG_LOGIC("Queue full -- dropping pkt");
        DropBeforeEnqueue(item, LIMIT_EXCEEDED_DROP);
        return false;
    }

    // --- Probabilistic ECN marking ---
    // Mark() only sets CE on ECT-capable packets; non-ECT packets (e.g. pure
    // ACKs in the reverse path) are left untouched and never dropped here.
    bool shouldMark = false;
    if (m_deterministicMarking)
    {
        double& phase = m_markAccumulator[flowHash];
        phase += mp;
        if (phase >= 1.0)
        {
            phase -= 1.0;
            shouldMark = true;
        }
    }
    else
    {
        shouldMark = m_uv->GetValue() < mp;
    }
    if (shouldMark)
    {
        Mark(item, LOAD_MARK);
    }

    bool retval = GetInternalQueue(0)->Enqueue(item);
    NS_LOG_LOGIC("Packets " << GetInternalQueue(0)->GetNPackets() << " flows " << nActive
                            << " mp " << mp);
    return retval;
}

Ptr<QueueDiscItem>
LgccProxyQueueDisc::DoDequeue()
{
    NS_LOG_FUNCTION(this);
    Ptr<QueueDiscItem> item = GetInternalQueue(0)->Dequeue();
    if (!item)
    {
        NS_LOG_LOGIC("Queue empty");
        return nullptr;
    }
    return item;
}

Ptr<const QueueDiscItem>
LgccProxyQueueDisc::DoPeek()
{
    NS_LOG_FUNCTION(this);
    return GetInternalQueue(0)->Peek();
}

bool
LgccProxyQueueDisc::CheckConfig()
{
    NS_LOG_FUNCTION(this);
    if (GetNQueueDiscClasses() > 0)
    {
        NS_LOG_ERROR("LgccProxyQueueDisc cannot have classes");
        return false;
    }
    if (GetNPacketFilters() > 0)
    {
        NS_LOG_ERROR("LgccProxyQueueDisc needs no packet filter");
        return false;
    }
    if (GetNInternalQueues() == 0)
    {
        AddInternalQueue(
            CreateObjectWithAttributes<DropTailQueue<QueueDiscItem>>("MaxSize",
                                                                     QueueSizeValue(GetMaxSize())));
    }
    if (GetNInternalQueues() != 1)
    {
        NS_LOG_ERROR("LgccProxyQueueDisc needs 1 internal queue");
        return false;
    }
    return true;
}

void
LgccProxyQueueDisc::InitializeParams()
{
    NS_LOG_FUNCTION(this);
}

} // namespace ns3
