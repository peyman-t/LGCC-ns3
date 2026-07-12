// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-sender.h
 *
 * LGCC Sender Application for ns-3.
 *
 * Implements the LGCC rate control algorithm (Eqs. 14-15 from paper)
 * as an ns-3 Application. Each sender corresponds to one flow in one
 * LGCC congestion control loop.
 *
 * Supports both predictive (LGCC-P) and reactive (LGCC-R) modes,
 * as well as Oracle mode with perfect future knowledge.
 */

#ifndef LGCC_SENDER_H
#define LGCC_SENDER_H

#include "blockage-predictor.h"
#include "lgcc-red-queue.h"
#include "sub-thz-channel.h"

#include "ns3/application.h"
#include "ns3/event-id.h"
#include "ns3/nstime.h"
#include "ns3/ptr.h"
#include "ns3/socket.h"
#include "ns3/traced-callback.h"

namespace ns3 {

/**
 * Congestion control algorithm enumeration.
 */
enum class CcAlgorithm : uint8_t
{
    LGCC_PREDICTIVE = 0,
    LGCC_REACTIVE   = 1,
    ORACLE          = 2
};

/**
 * Per-flow LGCC rate control state.
 */
struct LgccFlowState
{
    double x;             // Send rate (bps)
    double xInit;         // Initial send rate
    double xMin;          // Minimum send rate
    double pHat;          // EWMA of ECN marking probability
    double gamma;         // Current step size
    double gammaInit;     // Initial (aggressive) step size
    double gammaConv;     // Converged (smooth) step size
    double phi1;          // Logarithm base parameter 1
    double phi2;          // Logarithm base parameter 2
    double alphaEwma;     // EWMA smoothing parameter
    double k;             // Current carrying capacity
    double g1, g2;        // Adaptive step size thresholds

    // Statistics
    double totalBytesSent;
    double totalBytesAcked;
    int ecnMarked;
    int totalAcks;

    void Init (double capacityBps);

    /**
     * Primal-Dual rate update (Eq. 14 from paper).
     */
    void UpdateRate (double ecnFraction, double carryingCapacity);

    /**
     * Dual-only rate update (Eq. 15 from paper).
     */
    void UpdateRateDual (double ecnFraction, double carryingCapacity);
};

/**
 * LgccSenderApp: ns-3 Application implementing LGCC rate control.
 *
 * This application generates UDP traffic at the LGCC-controlled rate
 * and processes feedback from the receiver/router to adjust its rate.
 */
class LgccSenderApp : public Application
{
  public:
    static TypeId GetTypeId ();

    LgccSenderApp ();
    ~LgccSenderApp () override;

    void SetCcAlgorithm (CcAlgorithm alg);
    void SetPredictionHorizon (double tauMs);
    void SetChannel (Ptr<SubThzChannel> channel);
    void SetPredictor (Ptr<BlockagePredictor> predictor);
    void SetQueue (Ptr<LgccRedQueue> queue);
    void SetRemote (Address addr, uint16_t port);
    void SetFlowId (uint32_t id);
    void SetNumFlows (uint32_t n);
    void SetLoopId (uint32_t id);

    // Access current state
    double GetSendRate () const;
    double GetCarryingCapacity () const;
    double GetEcnProbability () const;
    const LgccFlowState& GetFlowState () const;

    // Carrying capacity from downstream loop (set by LgccRouter)
    void SetDownstreamRate (double rateBps);

    // Tracing
    TracedCallback<double, double, double> m_rateTrace; // time, rate, capacity

  protected:
    void StartApplication () override;
    void StopApplication () override;

  private:
    void ScheduleSend ();
    void SendPacket ();
    void UpdateCarryingCapacity ();
    void PeriodicRateUpdate ();

    CcAlgorithm m_algorithm;
    double m_tauMs;
    LgccFlowState m_flowState;

    // Networking
    Ptr<Socket> m_socket;
    Address m_peerAddress;
    uint16_t m_peerPort;
    uint32_t m_flowId;
    uint32_t m_numFlows;
    uint32_t m_loopId;

    // Cross-layer
    Ptr<SubThzChannel> m_channel;
    Ptr<BlockagePredictor> m_predictor;
    Ptr<LgccRedQueue> m_queue;

    // Carrying capacity
    double m_linkCapacityBps;
    double m_downstreamRate;
    double m_carryingCapacity;

    // Timing
    Time m_updateInterval;
    EventId m_sendEvent;
    EventId m_updateEvent;
    bool m_running;

    // Packet
    uint32_t m_packetSize;
};

} // namespace ns3

#endif // LGCC_SENDER_H
