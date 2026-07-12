// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-red-queue.h
 *
 * LGCC-specific RED queue model implementing the dual algorithm (Eq. 17).
 * Marking probability: p_l[n] = [b_l[n] / max_th]_0^1
 */

#ifndef LGCC_RED_QUEUE_H
#define LGCC_RED_QUEUE_H

#include "ns3/object.h"
#include "ns3/nstime.h"

#include <vector>

namespace ns3 {

class LgccRedQueue : public Object
{
  public:
    static TypeId GetTypeId ();

    LgccRedQueue ();
    ~LgccRedQueue () override;

    void Initialize (double bufferBytes, double maxThreshold, double minThreshold = 1500.0);

    double ComputeMarkingProbability () const;
    double Enqueue (double bytes, double linkRateBps);
    void Dequeue (double bytes);

    double GetCurrentBytes () const;
    double GetPeakQueueBytes () const;
    double GetBufferSize () const;
    double GetMaxThreshold () const;
    double GetQueuingDelay (double linkRateBps) const;

    void Reset ();

  private:
    double m_bufferSize;
    double m_maxTh;
    double m_minTh;
    double m_currentBytes;
    double m_peakQueueBytes;
};

} // namespace ns3

#endif // LGCC_RED_QUEUE_H
