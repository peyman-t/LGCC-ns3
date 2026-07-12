// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * LGCC Relay Application for ns-3 (packet-level).
 *
 * Faithful port of the OMNeT++ TCPRelayApp ("LGCC router"): terminates each
 * incoming TCP connection (one loop ends here), opens ONE downstream LGCC
 * connection per incoming flow (the next loop), forwards the byte stream
 * through an application queue, and feeds the downstream flow's LGCC rate
 * back to the upstream sender as its carrying capacity, encoded in the
 * advertised receive window:
 *
 *     rwnd [bytes] = nextLoopRate/8 * backpressureRatio   (k = rwnd * 8 bit/s)
 *
 * The backpressure ratio shrinks the advertised capacity when the relay's
 * backlog (app queue + downstream TX buffer) exceeds the next-loop BDP
 * (OMNeT++ processRatesAndWeights):
 *     x = backlog / BDP;  x<=1 -> 1;  x>4.6 -> 0.05;
 *     else 1 - ((x-1)/2)^1.1 / 2;  floor 3000 bytes.
 *
 * Marking on the next loop comes from the shared bottleneck AQM (RED/ECN);
 * competing per-flow connections reach the dual equilibrium there, and their
 * rates propagate upstream per flow.
 */

#ifndef LGCC_RELAY_APP_H
#define LGCC_RELAY_APP_H

#include "ns3/application.h"
#include "ns3/data-rate.h"
#include "ns3/event-id.h"
#include "ns3/ipv4-address.h"
#include "ns3/packet.h"
#include "ns3/socket.h"
#include "ns3/tcp-header.h"
#include "ns3/tcp-socket-state.h"

#include <map>
#include <vector>

namespace ns3
{

class TcpLgccLoop;
class TcpSocketBase;

extern bool g_lgccRelayDebug; //!< 100 ms relay state dumps to stdout

class LgccRelayApp : public Application
{
  public:
    static TypeId GetTypeId();

    LgccRelayApp();
    ~LgccRelayApp() override;

    /** Per-flow snapshot for external logging. */
    struct FlowDiag
    {
        double advCapBps;     //!< Carrying capacity currently advertised upstream
        double downRateBps;   //!< Downstream LGCC rate
        uint64_t backlogBytes; //!< App queue + downstream TX buffer occupancy
    };

    /** Snapshot all flows (index = accept order). */
    void GetFlowDiag(std::vector<FlowDiag>& out) const;

    /**
     * Update the next-loop link rate (e.g. on blockage).  OMNeT++ LGCC2
     * re-reads the egress PPP rate on every ACK (lgcc_phyRate); here the
     * runner pushes the change, which updates LinkRateBps on all
     * downstream LGCC senders so their per-ACK clamp tracks the device.
     */
    void SetDownLinkRate(double bps);

  protected:
    void DoDispose() override;
    void StartApplication() override;
    void StopApplication() override;

  private:
    struct FlowState
    {
        Ptr<Socket> upSocket;
        Ptr<Socket> downSocket;
        Ptr<TcpLgccLoop> ops;   //!< Downstream congestion ops (rate source)
        uint64_t backlogBytes{0}; //!< Bytes received upstream, not yet given to TCP
        bool downConnected{false};
        double advCapBps{0};
        uint32_t flowIndex{0};
        double smoothedBacklog{0}; //!< EWMA of backlog for the backpressure ratio
        // Debug taps (socket trace sources)
        uint32_t dbgCwnd{0};
        uint32_t dbgInFlight{0};
        uint32_t dbgRwnd{0};
        uint64_t dbgPacingBps{0};
        uint8_t dbgCongState{0};
        uint64_t dbgTxBytes{0};
    };

    static void TraceU32(uint32_t* slot, uint32_t oldV, uint32_t newV);
    static void TraceRate(uint64_t* slot, DataRate oldV, DataRate newV);
    static void TraceCong(uint8_t* slot,
                          TcpSocketState::TcpCongState_t oldV,
                          TcpSocketState::TcpCongState_t newV);
    static void TraceTx(uint64_t* slot,
                        Ptr<const Packet> p,
                        const TcpHeader& h,
                        Ptr<const TcpSocketBase> sock);
    void HandleAccept(Ptr<Socket> socket, const Address& from);
    void HandleUpRead(Ptr<Socket> socket);
    void HandleDownConnected(Ptr<Socket> socket);
    void HandleDownFailed(Ptr<Socket> socket);
    void HandleDownSend(Ptr<Socket> socket, uint32_t available);
    void TryForward(FlowState& fs);
    void UpdateFeedback(FlowState& fs);
    void FeedbackTick();

    FlowState* FindByDown(Ptr<Socket> socket);

    // --- Configuration ---
    uint16_t m_localPort;     //!< Upstream listen port
    Ipv4Address m_sinkAddress; //!< Next-loop destination
    uint16_t m_sinkBasePort;  //!< Flow i connects to sinkBasePort + stride*i
    uint16_t m_sinkPortStride; //!< 1 = per-flow ports (sinks); 0 = one port
                               //!< (next relay accepts many flows)
    double m_downLinkRateBps; //!< LinkRateBps for downstream LGCC senders
    double m_initCapBps;      //!< Bootstrap carrying capacity before the
                              //!< downstream rate exists (OMNeT++: x_init)
    Time m_interval;          //!< Feedback refresh period
    uint32_t m_sndBufSize;    //!< Downstream socket send buffer (for occupancy)

    // --- State ---
    Ptr<Socket> m_listenSocket;
    std::map<Ptr<Socket>, FlowState> m_flows; //!< keyed by upstream socket
    uint32_t m_flowCount;
    EventId m_tickEvent;
    uint64_t m_totalRx;
};

} // namespace ns3

#endif // LGCC_RELAY_APP_H
