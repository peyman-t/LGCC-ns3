// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * LGCC Relay Application (see header).  Blueprint: OMNeT++ TCPRelayApp.cc.
 */

#include "lgcc-relay-app.h"

#include "tcp-lgcc-loop.h"

#include "ns3/boolean.h"
#include "ns3/double.h"
#include "ns3/inet-socket-address.h"
#include "ns3/log.h"
#include "ns3/packet.h"
#include "ns3/simulator.h"
#include "ns3/tcp-socket-base.h"
#include "ns3/tcp-socket-factory.h"
#include "ns3/uinteger.h"

#include <algorithm>
#include <cmath>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("LgccRelayApp");
NS_OBJECT_ENSURE_REGISTERED(LgccRelayApp);

bool g_lgccRelayDebug = false; //!< Set true (e.g. from a runner) for 100 ms dumps

TypeId
LgccRelayApp::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::LgccRelayApp")
            .SetParent<Application>()
            .AddConstructor<LgccRelayApp>()
            .SetGroupName("Applications")
            .AddAttribute("LocalPort",
                          "Upstream listen port",
                          UintegerValue(7000),
                          MakeUintegerAccessor(&LgccRelayApp::m_localPort),
                          MakeUintegerChecker<uint16_t>())
            .AddAttribute("SinkAddress",
                          "Next-loop destination address",
                          Ipv4AddressValue(),
                          MakeIpv4AddressAccessor(&LgccRelayApp::m_sinkAddress),
                          MakeIpv4AddressChecker())
            .AddAttribute("SinkBasePort",
                          "Flow i connects to SinkBasePort + SinkPortStride*i",
                          UintegerValue(9000),
                          MakeUintegerAccessor(&LgccRelayApp::m_sinkBasePort),
                          MakeUintegerChecker<uint16_t>())
            .AddAttribute("SinkPortStride",
                          "1 = per-flow destination ports; 0 = single port "
                          "(chaining into another relay)",
                          UintegerValue(1),
                          MakeUintegerAccessor(&LgccRelayApp::m_sinkPortStride),
                          MakeUintegerChecker<uint16_t>())
            .AddAttribute("DownLinkRateBps",
                          "LinkRateBps for downstream LGCC senders (next-loop clamp)",
                          DoubleValue(1e9),
                          MakeDoubleAccessor(&LgccRelayApp::m_downLinkRateBps),
                          MakeDoubleChecker<double>(0))
            .AddAttribute("InitCapBps",
                          "Bootstrap carrying capacity advertised upstream before "
                          "the downstream rate is established",
                          DoubleValue(10e6),
                          MakeDoubleAccessor(&LgccRelayApp::m_initCapBps),
                          MakeDoubleChecker<double>(0))
            .AddAttribute("Interval",
                          "Feedback refresh period",
                          TimeValue(MilliSeconds(1)),
                          MakeTimeAccessor(&LgccRelayApp::m_interval),
                          MakeTimeChecker());
    return tid;
}

LgccRelayApp::LgccRelayApp()
    : m_localPort(7000),
      m_sinkBasePort(9000),
      m_sinkPortStride(1),
      m_downLinkRateBps(1e9),
      m_initCapBps(10e6),
      m_interval(MilliSeconds(1)),
      m_sndBufSize(64 * 1024 * 1024),
      m_flowCount(0),
      m_totalRx(0)
{
    NS_LOG_FUNCTION(this);
}

LgccRelayApp::~LgccRelayApp()
{
    NS_LOG_FUNCTION(this);
}

void
LgccRelayApp::DoDispose()
{
    m_listenSocket = nullptr;
    m_flows.clear();
    Application::DoDispose();
}

void
LgccRelayApp::GetFlowDiag(std::vector<FlowDiag>& out) const
{
    out.clear();
    out.resize(m_flowCount, FlowDiag{0, 0, 0});
    for (const auto& kv : m_flows)
    {
        const FlowState& fs = kv.second;
        if (fs.flowIndex >= out.size())
        {
            continue;
        }
        uint64_t txOcc = 0;
        if (fs.downSocket)
        {
            uint32_t avail = fs.downSocket->GetTxAvailable();
            txOcc = (avail < m_sndBufSize) ? (m_sndBufSize - avail) : 0;
        }
        out[fs.flowIndex] = FlowDiag{fs.advCapBps,
                                     fs.ops ? fs.ops->GetLgccRate() : 0.0,
                                     fs.backlogBytes + txOcc};
    }
}

void
LgccRelayApp::SetDownLinkRate(double bps)
{
    double scale = (m_downLinkRateBps > 0) ? bps / m_downLinkRateBps : 1.0;
    m_downLinkRateBps = bps;
    for (auto& kv : m_flows)
    {
        FlowState& fs = kv.second;
        if (fs.ops)
        {
            fs.ops->SetAttribute("LinkRateBps", DoubleValue(bps));
        }
        // Genuine capacity DROP: reseed the advertised cap proportionally so
        // the collapse propagates upstream in one tick (sudden-decrease
        // fidelity).  Capacity RISES are deliberately NOT reseeded: they
        // climb the regular +15%/tick limiter, which slope-bounds the
        // collective refill -- an instantaneous upstream re-opening made all
        // flows rise-snap into their cwnd slack in lockstep and piled a
        // ~400-packet transient at the just-restored bottleneck.
        if (fs.upSocket && fs.advCapBps > 0 && scale < 1.0)
        {
            double capBps = std::max(3000.0 * 8.0, fs.advCapBps * scale);
            uint32_t rcvBuf = static_cast<uint32_t>(
                std::min(capBps / 8.0, static_cast<double>(1u << 30)));
            fs.upSocket->SetAttribute("RcvBufSize", UintegerValue(rcvBuf));
            fs.advCapBps = rcvBuf * 8.0;
        }
    }
}

void
LgccRelayApp::StartApplication()
{
    NS_LOG_FUNCTION(this);

    m_listenSocket = Socket::CreateSocket(GetNode(), TcpSocketFactory::GetTypeId());
    // Large receive buffer at listen time so the window-scale option
    // negotiated on SYN-ACK can express large advertised windows later
    // (the rwnd field carries the carrying capacity).  Shrunk per-flow
    // right after accept.
    m_listenSocket->SetAttribute("RcvBufSize", UintegerValue(1 << 30));
    InetSocketAddress local(Ipv4Address::GetAny(), m_localPort);
    if (m_listenSocket->Bind(local) != 0)
    {
        NS_FATAL_ERROR("LgccRelayApp failed to bind port " << m_localPort);
    }
    m_listenSocket->Listen();
    m_listenSocket->SetAcceptCallback(
        MakeNullCallback<bool, Ptr<Socket>, const Address&>(),
        MakeCallback(&LgccRelayApp::HandleAccept, this));

    m_tickEvent = Simulator::Schedule(m_interval, &LgccRelayApp::FeedbackTick, this);
}

void
LgccRelayApp::StopApplication()
{
    NS_LOG_FUNCTION(this);
    m_tickEvent.Cancel();
    if (m_listenSocket)
    {
        m_listenSocket->Close();
    }
    for (auto& kv : m_flows)
    {
        if (kv.second.upSocket)
        {
            kv.second.upSocket->Close();
        }
        if (kv.second.downSocket)
        {
            kv.second.downSocket->Close();
        }
    }
}

void
LgccRelayApp::HandleAccept(Ptr<Socket> socket, const Address& from)
{
    NS_LOG_FUNCTION(this << socket << from);

    FlowState fs;
    fs.upSocket = socket;
    fs.flowIndex = m_flowCount++;

    // Bootstrap carrying capacity (OMNeT++: the first feedback uses the
    // downstream x_init); rwnd = rate/8 bytes.
    uint32_t bootBuf = std::max(3000u, static_cast<uint32_t>(m_initCapBps / 8.0));
    socket->SetAttribute("RcvBufSize", UintegerValue(bootBuf));
    fs.advCapBps = bootBuf * 8.0;
    socket->SetRecvCallback(MakeCallback(&LgccRelayApp::HandleUpRead, this));

    // One downstream LGCC connection per incoming flow.
    Ptr<Socket> down = Socket::CreateSocket(GetNode(), TcpSocketFactory::GetTypeId());
    Ptr<TcpSocketBase> downBase = down->GetObject<TcpSocketBase>();
    NS_ABORT_MSG_IF(!downBase, "LgccRelayApp requires TcpSocketBase");

    Ptr<TcpLgccLoop> ops = CreateObject<TcpLgccLoop>(); // picks up Config defaults
    ops->SetAttribute("LinkRateBps", DoubleValue(m_downLinkRateBps));
    ops->SetAttribute("UseRwndCap", BooleanValue(true));
    downBase->SetCongestionControlAlgorithm(ops);

    UintegerValue sndBuf;
    down->GetAttribute("SndBufSize", sndBuf);
    m_sndBufSize = sndBuf.Get();

    fs.downSocket = down;
    fs.ops = ops;

    down->Bind();
    uint16_t port =
        static_cast<uint16_t>(m_sinkBasePort + m_sinkPortStride * fs.flowIndex);
    down->Connect(InetSocketAddress(m_sinkAddress, port));
    down->SetConnectCallback(MakeCallback(&LgccRelayApp::HandleDownConnected, this),
                             MakeCallback(&LgccRelayApp::HandleDownFailed, this));
    down->SetSendCallback(MakeCallback(&LgccRelayApp::HandleDownSend, this));

    NS_LOG_INFO("Relay accepted flow " << fs.flowIndex << " -> sink port " << port);
    m_flows[socket] = fs;

    if (g_lgccRelayDebug)
    {
        FlowState& ref = m_flows[socket];
        downBase->TraceConnectWithoutContext("CongestionWindow",
                                             MakeBoundCallback(&LgccRelayApp::TraceU32,
                                                               &ref.dbgCwnd));
        downBase->TraceConnectWithoutContext("BytesInFlight",
                                             MakeBoundCallback(&LgccRelayApp::TraceU32,
                                                               &ref.dbgInFlight));
        downBase->TraceConnectWithoutContext("RWND",
                                             MakeBoundCallback(&LgccRelayApp::TraceU32,
                                                               &ref.dbgRwnd));
        downBase->TraceConnectWithoutContext("PacingRate",
                                             MakeBoundCallback(&LgccRelayApp::TraceRate,
                                                               &ref.dbgPacingBps));
        downBase->TraceConnectWithoutContext("CongState",
                                             MakeBoundCallback(&LgccRelayApp::TraceCong,
                                                               &ref.dbgCongState));
        downBase->TraceConnectWithoutContext("Tx",
                                             MakeBoundCallback(&LgccRelayApp::TraceTx,
                                                               &ref.dbgTxBytes));
    }
}

void
LgccRelayApp::TraceU32(uint32_t* slot, uint32_t /*oldV*/, uint32_t newV)
{
    *slot = newV;
}

void
LgccRelayApp::TraceRate(uint64_t* slot, DataRate /*oldV*/, DataRate newV)
{
    *slot = newV.GetBitRate();
}

void
LgccRelayApp::TraceCong(uint8_t* slot,
                        TcpSocketState::TcpCongState_t /*oldV*/,
                        TcpSocketState::TcpCongState_t newV)
{
    *slot = static_cast<uint8_t>(newV);
}

void
LgccRelayApp::TraceTx(uint64_t* slot,
                      Ptr<const Packet> p,
                      const TcpHeader& /*h*/,
                      Ptr<const TcpSocketBase> /*sock*/)
{
    *slot += p->GetSize();
}

void
LgccRelayApp::HandleUpRead(Ptr<Socket> socket)
{
    auto it = m_flows.find(socket);
    if (it == m_flows.end())
    {
        return;
    }
    FlowState& fs = it->second;

    Ptr<Packet> p;
    while ((p = socket->Recv()))
    {
        if (p->GetSize() == 0)
        {
            break;
        }
        fs.backlogBytes += p->GetSize();
        m_totalRx += p->GetSize();
    }
    TryForward(fs);
    // Feedback (rwnd update) happens on the periodic tick only: per-packet
    // updates would re-step the backlog EWMA and the cap step limiter at
    // microsecond cadence, defeating both.
}

void
LgccRelayApp::HandleDownConnected(Ptr<Socket> socket)
{
    FlowState* fs = FindByDown(socket);
    if (fs)
    {
        fs->downConnected = true;
        TryForward(*fs);
    }
}

void
LgccRelayApp::HandleDownFailed(Ptr<Socket> socket)
{
    NS_LOG_WARN("LgccRelayApp downstream connection failed");
}

void
LgccRelayApp::HandleDownSend(Ptr<Socket> socket, uint32_t /*available*/)
{
    FlowState* fs = FindByDown(socket);
    if (fs)
    {
        TryForward(*fs);
    }
}

LgccRelayApp::FlowState*
LgccRelayApp::FindByDown(Ptr<Socket> socket)
{
    for (auto& kv : m_flows)
    {
        if (kv.second.downSocket == socket)
        {
            return &kv.second;
        }
    }
    return nullptr;
}

void
LgccRelayApp::TryForward(FlowState& fs)
{
    if (!fs.downConnected)
    {
        return;
    }
    while (fs.backlogBytes > 0)
    {
        uint32_t avail = fs.downSocket->GetTxAvailable();
        if (avail == 0)
        {
            break;
        }
        uint32_t n = static_cast<uint32_t>(
            std::min<uint64_t>({fs.backlogBytes, avail, 64 * 1024}));
        int sent = fs.downSocket->Send(Create<Packet>(n));
        if (sent <= 0)
        {
            break;
        }
        fs.backlogBytes -= static_cast<uint32_t>(sent);
    }
}

void
LgccRelayApp::UpdateFeedback(FlowState& fs)
{
    if (!fs.upSocket || !fs.ops)
    {
        return;
    }

    double drate = fs.ops->GetLgccRate();
    if (drate <= 0)
    {
        return; // keep bootstrap until the downstream rate exists
    }

    // Backlog = app queue + downstream TCP send buffer occupancy
    // (OMNeT++ getSendQueueSize).  EWMA-smoothed: at millisecond feedback
    // granularity the instantaneous backlog swings with single ACK bursts,
    // and the resulting rwnd dips read upstream as (false) sudden capacity
    // drops.
    uint32_t avail = fs.downSocket->GetTxAvailable();
    uint64_t txOcc = (avail < m_sndBufSize) ? (m_sndBufSize - avail) : 0;
    double backlogNow = static_cast<double>(fs.backlogBytes + txOcc);
    fs.smoothedBacklog = 0.9 * fs.smoothedBacklog + 0.1 * backlogNow;
    double backlog = fs.smoothedBacklog;

    Time minRtt = fs.ops->GetLgccMinRtt();
    double rttS = (minRtt < Time::Max() && minRtt > Time(0)) ? minRtt.GetSeconds() : 0.002;
    // OMNeT++ getNextBDP, floored at ~25 packets: at low rates (blocked
    // link, short RTT) the raw BDP shrinks to a few KB and transient
    // backlogs read as huge multiples, over-throttling the upstream to a
    // fraction of the blocked share.
    double bdp = std::max(25.0 * 1448.0, drate * rttS / 8.0);

    // OMNeT++ processRatesAndWeights rateRatio, with a smooth tail: the
    // original hard floor (x>4.6 -> 0.05) is a cliff that, on a 1 ms loop
    // (BDP ~30 KB, so 4.6*BDP is ~1 ms of transient), turns every ramp
    // overshoot into a full-cascade collapse and a ~25 ms limit cycle.
    // 1.5/x continues the curve continuously at x=3 (both give 0.5) and
    // makes input scale as ~1/backlog, so the backlog self-stabilizes.
    // One BDP of the TX-buffer occupancy is bytes in flight (sent, not yet
    // ACKed) -- queueing that is healthy, not backlog.  Discount it so the
    // curve does not impose a permanent throttle at perfect equilibrium.
    double x = std::max(0.0, backlog / bdp - 1.0);
    double ratio = 1.0;
    if (x > 3.0)
    {
        ratio = 1.5 / x;
    }
    else if (x > 1.0)
    {
        ratio = 1.0 - std::pow((x - 1.0) / 2.0, 1.1) / 2.0;
    }

    double capBps = std::max(3000.0 * 8.0, drate * ratio);
    // Symmetric step limits (+/-15% per tick): backlog-integrator noise
    // must not reach the senders as deep dips with slow recoveries (the
    // old -50%/+15% asymmetry sustained a ~25 ms limit cycle around the
    // fixed point).  A genuine capacity change bypasses the limits via
    // forceFeedback so the sudden-drop path stays millisecond-fast.
    if (fs.advCapBps > 0)
    {
        capBps = std::min(capBps, fs.advCapBps * 1.15);
        capBps = std::max(capBps, fs.advCapBps * 0.85);
    }
    uint32_t rcvBuf =
        static_cast<uint32_t>(std::min(capBps / 8.0, static_cast<double>(1u << 30)));
    fs.upSocket->SetAttribute("RcvBufSize", UintegerValue(rcvBuf));
    fs.advCapBps = rcvBuf * 8.0;
}

void
LgccRelayApp::FeedbackTick()
{
    for (auto& kv : m_flows)
    {
        TryForward(kv.second);
        UpdateFeedback(kv.second);
    }

    static double lastDbg = 0;
    double now = Simulator::Now().GetSeconds();
    if (g_lgccRelayDebug && now - lastDbg >= 0.1)
    {
        lastDbg = now;
        for (auto& kv : m_flows)
        {
            FlowState& fs = kv.second;
            uint32_t avail = fs.downSocket ? fs.downSocket->GetTxAvailable() : 0;
            uint64_t txOcc = (avail < m_sndBufSize) ? (m_sndBufSize - avail) : 0;
            std::cout << "RELAYDBG t=" << now << " flow=" << fs.flowIndex
                      << " appQ=" << fs.backlogBytes << " txOcc=" << txOcc
                      << " drate=" << (fs.ops ? fs.ops->GetLgccRate() / 1e6 : 0)
                      << " adv=" << fs.advCapBps / 1e6 << " cwnd=" << fs.dbgCwnd
                      << " inflight=" << fs.dbgInFlight << " rwnd=" << fs.dbgRwnd
                      << " pacing=" << fs.dbgPacingBps / 1000000.0
                      << " congState=" << static_cast<int>(fs.dbgCongState)
                      << " txBytes=" << fs.dbgTxBytes << std::endl;
        }
    }
    m_tickEvent = Simulator::Schedule(m_interval, &LgccRelayApp::FeedbackTick, this);
}

} // namespace ns3
