// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-red-queue.cc
 *
 * LGCC RED queue dual algorithm implementation.
 */

#include "lgcc-red-queue.h"

#include "ns3/log.h"

#include <algorithm>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("LgccRedQueue");
NS_OBJECT_ENSURE_REGISTERED (LgccRedQueue);

TypeId
LgccRedQueue::GetTypeId ()
{
    static TypeId tid =
        TypeId ("ns3::LgccRedQueue")
            .SetParent<Object> ()
            .SetGroupName ("LgccSubthz")
            .AddConstructor<LgccRedQueue> ();
    return tid;
}

LgccRedQueue::LgccRedQueue ()
    : m_bufferSize (500000),
      m_maxTh (75000),
      m_minTh (1500),
      m_currentBytes (0),
      m_peakQueueBytes (0)
{
}

LgccRedQueue::~LgccRedQueue ()
{
}

void
LgccRedQueue::Initialize (double bufferBytes, double maxThreshold, double minThreshold)
{
    m_bufferSize = bufferBytes;
    m_maxTh = maxThreshold;
    m_minTh = minThreshold;
    m_currentBytes = 0;
    m_peakQueueBytes = 0;
}

double
LgccRedQueue::ComputeMarkingProbability () const
{
    // Paper Table II: minth=1 packet (1500B), maxth=75 kB, w_q=1, maxp=1
    // p = [(b - minth) / (maxth - minth)]_0^1
    if (m_currentBytes <= m_minTh)
    {
        return 0.0;
    }
    double range = m_maxTh - m_minTh;
    if (range <= 0)
    {
        return (m_currentBytes > m_minTh) ? 1.0 : 0.0;
    }
    return std::max (0.0, std::min (1.0, (m_currentBytes - m_minTh) / range));
}

double
LgccRedQueue::Enqueue (double bytes, double linkRateBps)
{
    m_currentBytes += bytes;
    if (m_currentBytes > m_bufferSize)
    {
        m_currentBytes = m_bufferSize; // Tail drop
    }
    m_peakQueueBytes = std::max (m_peakQueueBytes, m_currentBytes);

    return GetQueuingDelay (linkRateBps);
}

void
LgccRedQueue::Dequeue (double bytes)
{
    m_currentBytes = std::max (0.0, m_currentBytes - bytes);
}

double
LgccRedQueue::GetCurrentBytes () const
{
    return m_currentBytes;
}

double
LgccRedQueue::GetPeakQueueBytes () const
{
    return m_peakQueueBytes;
}

double
LgccRedQueue::GetBufferSize () const
{
    return m_bufferSize;
}

double
LgccRedQueue::GetMaxThreshold () const
{
    return m_maxTh;
}

double
LgccRedQueue::GetQueuingDelay (double linkRateBps) const
{
    return (linkRateBps > 0) ? (m_currentBytes * 8.0 / linkRateBps) : 0;
}

void
LgccRedQueue::Reset ()
{
    m_currentBytes = 0;
    m_peakQueueBytes = 0;
}

} // namespace ns3
