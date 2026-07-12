// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * ton-split-chain: plain split-TCP baseline for the chained-transport paper.
 *
 *   N senders --- 10G/0.5ms --- [relay] --- nomBps/bDelay RED/ECN --- sink
 *
 * relayMode = none  : relay is a plain IP router; flows run END-TO-END with
 *                     the configured TCP (cubic | bbr).
 * relayMode = split : relay TERMINATES each incoming TCP connection and
 *                     re-originates one next-loop connection per flow with the
 *                     same configured TCP.  Forwarding uses a bounded per-flow
 *                     application buffer; backpressure is purely standard TCP
 *                     flow control (the relay stops draining its upstream
 *                     socket when the buffer is full, so the advertised window
 *                     closes).  NO carrying-capacity signaling, NO custom
 *                     marking: this isolates the benefit of connection
 *                     splitting from that of the LGCC rate law.
 *
 * Topology, blockage machinery, logging schema, and RED configuration match
 * ton-lgcc-chain.cc so results are directly comparable.
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <deque>
#include <fstream>
#include <map>
#include <random>
#include <sys/stat.h>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("TonSplitChain");

static std::vector<uint64_t> g_rxBytes;
static std::vector<uint64_t> g_rxBytesPrev;
static Ptr<QueueDisc> g_redQ;
static Ptr<PointToPointNetDevice> g_bottleDev;
static double g_linkBps = 1e9;

static void
SetPhyRate(double bps)
{
    g_linkBps = bps;
    if (g_bottleDev)
    {
        g_bottleDev->SetAttribute("DataRate",
                                  DataRateValue(DataRate(static_cast<uint64_t>(bps))));
    }
    if (g_redQ)
    {
        g_redQ->SetAttributeFailSafe("LinkBandwidth",
                                     DataRateValue(DataRate(static_cast<uint64_t>(bps))));
    }
}

struct BlockageEvent
{
    double start;
    double duration;
};

// Poisson blockage arrivals (identical generator to ton-lgcc-chain).
static std::vector<BlockageEvent>
MakeStochasticSchedule(uint64_t seed,
                       double simTime,
                       double lambda,
                       double warmup,
                       double meanDuration,
                       double durationJitter)
{
    std::mt19937_64 rng(seed);
    std::exponential_distribution<double> interarrival(lambda);
    double dMin = std::max(0.001, meanDuration - durationJitter);
    double dMax = std::max(dMin, meanDuration + durationJitter);
    std::uniform_real_distribution<double> durationDist(dMin, dMax);

    std::vector<BlockageEvent> events;
    double t = warmup + interarrival(rng);
    while (t + dMax < simTime)
    {
        double d = durationDist(rng);
        events.push_back({t, d});
        t += d + interarrival(rng);
    }
    return events;
}

static void
EnsureParentDir(const std::string& path)
{
    size_t pos = 0;
    while ((pos = path.find('/', pos + 1)) != std::string::npos)
    {
        mkdir(path.substr(0, pos).c_str(), 0755);
    }
}

// ============================================================
//  PlainRelayApp: split-TCP relay with standard flow control
// ============================================================
class PlainRelayApp : public Application
{
  public:
    static TypeId GetTypeId()
    {
        static TypeId tid = TypeId("PlainRelayApp")
                                .SetParent<Application>()
                                .AddConstructor<PlainRelayApp>();
        return tid;
    }

    void Configure(uint16_t localPort,
                   Ipv4Address sinkAddr,
                   uint16_t sinkBasePort,
                   uint32_t bufBytes,
                   uint32_t segSize,
                   uint32_t rcvBufBytes,
                   uint32_t sndBufBytes)
    {
        m_localPort = localPort;
        m_sinkAddr = sinkAddr;
        m_sinkBasePort = sinkBasePort;
        m_bufBytes = bufBytes;
        m_segSize = segSize;
        m_rcvBuf = rcvBufBytes;
        m_sndBuf = sndBufBytes;
    }

    uint64_t TotalBacklog() const
    {
        uint64_t sum = 0;
        for (const auto& kv : m_flows)
        {
            sum += kv.second->buffered;
            if (kv.second->down)
            {
                Ptr<TcpSocketBase> tsb = DynamicCast<TcpSocketBase>(kv.second->down);
                if (tsb)
                {
                    // Unsent bytes waiting in the downstream TX buffer.
                    sum += tsb->GetTxAvailable() < m_sndBuf
                               ? (m_sndBuf - tsb->GetTxAvailable())
                               : 0;
                }
            }
        }
        return sum;
    }

  private:
    struct Flow
    {
        Ptr<Socket> up;
        Ptr<Socket> down;
        std::deque<uint8_t> buf; // bounded application buffer
        uint64_t buffered{0};
        bool downConnected{false};
        bool upClosed{false};
        uint32_t index{0};
    };

    void StartApplication() override
    {
        m_listen = Socket::CreateSocket(GetNode(), TcpSocketFactory::GetTypeId());
        m_listen->Bind(InetSocketAddress(Ipv4Address::GetAny(), m_localPort));
        m_listen->Listen();
        m_listen->SetAcceptCallback(
            MakeNullCallback<bool, Ptr<Socket>, const Address&>(),
            MakeCallback(&PlainRelayApp::HandleAccept, this));
    }

    void StopApplication() override
    {
        if (m_listen)
        {
            m_listen->Close();
        }
        for (auto& kv : m_flows)
        {
            if (kv.second->up)
            {
                kv.second->up->Close();
            }
            if (kv.second->down)
            {
                kv.second->down->Close();
            }
        }
    }

    void HandleAccept(Ptr<Socket> s, const Address& from)
    {
        auto fl = std::make_shared<Flow>();
        fl->up = s;
        fl->index = m_count++;
        m_flows[s] = fl;

        // Bound the relay-side socket buffers so that backpressure actually
        // propagates: upstream RX buffer + app buffer + downstream TX buffer
        // are the ONLY relay memory a flow can occupy.
        s->SetAttribute("RcvBufSize", UintegerValue(m_rcvBuf));
        s->SetRecvCallback(MakeCallback(&PlainRelayApp::HandleUpRead, this));
        s->SetCloseCallbacks(MakeCallback(&PlainRelayApp::HandleUpClose, this),
                             MakeCallback(&PlainRelayApp::HandleUpClose, this));

        // Open the next-loop connection with the node's default TCP type.
        Ptr<Socket> d = Socket::CreateSocket(GetNode(), TcpSocketFactory::GetTypeId());
        d->SetAttribute("SndBufSize", UintegerValue(m_sndBuf));
        fl->down = d;
        m_bySock[d] = fl;
        d->Bind();
        d->Connect(InetSocketAddress(m_sinkAddr,
                                     static_cast<uint16_t>(m_sinkBasePort + fl->index)));
        d->SetConnectCallback(MakeCallback(&PlainRelayApp::HandleDownConnected, this),
                              MakeCallback(&PlainRelayApp::HandleDownFailed, this));
        d->SetSendCallback(MakeCallback(&PlainRelayApp::HandleDownSend, this));
    }

    // Drain the upstream socket into the bounded app buffer.  When the
    // buffer is full, un-read data stays in the socket RX buffer and the
    // advertised window closes -- standard split-TCP backpressure.
    uint64_t DrainUp(std::shared_ptr<Flow> fl)
    {
        uint64_t pulled = 0;
        if (!fl->up || fl->upClosed)
        {
            return 0;
        }
        while (fl->buffered < m_bufBytes)
        {
            uint32_t room = static_cast<uint32_t>(m_bufBytes - fl->buffered);
            Ptr<Packet> p = fl->up->Recv(std::min(room, 64 * 1024u), 0);
            if (!p || p->GetSize() == 0)
            {
                break;
            }
            std::vector<uint8_t> tmp(p->GetSize());
            p->CopyData(tmp.data(), tmp.size());
            fl->buf.insert(fl->buf.end(), tmp.begin(), tmp.end());
            fl->buffered += tmp.size();
            pulled += tmp.size();
        }
        return pulled;
    }

    void HandleUpRead(Ptr<Socket> s)
    {
        auto it = m_flows.find(s);
        if (it != m_flows.end())
        {
            Pump(it->second);
        }
    }

    void HandleUpClose(Ptr<Socket> s)
    {
        auto it = m_flows.find(s);
        if (it == m_flows.end())
        {
            return;
        }
        it->second->upClosed = true;
        if (it->second->buffered == 0 && it->second->down)
        {
            it->second->down->Close();
        }
    }

    void HandleDownConnected(Ptr<Socket> d)
    {
        auto it = m_bySock.find(d);
        if (it == m_bySock.end())
        {
            return;
        }
        it->second->downConnected = true;
        Pump(it->second);
    }

    void HandleDownFailed(Ptr<Socket> d)
    {
        NS_LOG_WARN("PlainRelayApp: downstream connect failed");
    }

    void HandleDownSend(Ptr<Socket> d, uint32_t)
    {
        auto it = m_bySock.find(d);
        if (it != m_bySock.end())
        {
            Pump(it->second);
        }
    }

    uint64_t SendSome(std::shared_ptr<Flow> fl)
    {
        if (!fl->downConnected)
        {
            return 0;
        }
        uint64_t total = 0;
        while (fl->buffered > 0 && fl->down->GetTxAvailable() > 0)
        {
            uint32_t chunk = std::min({static_cast<uint32_t>(fl->buffered),
                                       fl->down->GetTxAvailable(),
                                       64 * 1024u});
            std::vector<uint8_t> tmp(fl->buf.begin(), fl->buf.begin() + chunk);
            Ptr<Packet> p = Create<Packet>(tmp.data(), chunk);
            int sent = fl->down->Send(p);
            if (sent <= 0)
            {
                break;
            }
            fl->buf.erase(fl->buf.begin(), fl->buf.begin() + sent);
            fl->buffered -= static_cast<uint64_t>(sent);
            total += static_cast<uint64_t>(sent);
        }
        return total;
    }

    // Flat pump loop (send + refill until neither makes progress); avoids
    // any recursion between the read and send paths.
    void Pump(std::shared_ptr<Flow> fl)
    {
        while (true)
        {
            uint64_t sent = SendSome(fl);
            uint64_t pulled = DrainUp(fl);
            if (sent == 0 && pulled == 0)
            {
                break;
            }
        }
        if (fl->upClosed && fl->buffered == 0 && fl->down)
        {
            fl->down->Close();
        }
    }

    uint16_t m_localPort{7000};
    Ipv4Address m_sinkAddr;
    uint16_t m_sinkBasePort{9000};
    uint32_t m_bufBytes{256 * 1024};
    uint32_t m_segSize{1448};
    uint32_t m_rcvBuf{256 * 1024};
    uint32_t m_sndBuf{512 * 1024};
    Ptr<Socket> m_listen;
    uint32_t m_count{0};
    std::map<Ptr<Socket>, std::shared_ptr<Flow>> m_flows;  // keyed by upstream socket
    std::map<Ptr<Socket>, std::shared_ptr<Flow>> m_bySock; // keyed by downstream socket
};

static Ptr<PlainRelayApp> g_relay;

static void
SinkRx(uint32_t idx, Ptr<const Packet> p, const Address&)
{
    g_rxBytes[idx] += p->GetSize();
}

static void
LogInterval(std::ofstream* ofs, double step)
{
    double now = Simulator::Now().GetSeconds();
    double agg = 0;
    std::vector<double> rates(g_rxBytes.size(), 0.0);
    for (size_t i = 0; i < g_rxBytes.size(); i++)
    {
        rates[i] = (g_rxBytes[i] - g_rxBytesPrev[i]) * 8.0 / step;
        g_rxBytesPrev[i] = g_rxBytes[i];
        agg += rates[i];
    }

    double qDelay = g_redQ ? g_redQ->GetNBytes() * 8.0 / g_linkBps : 0.0;

    double sum = 0;
    double sumSq = 0;
    for (double r : rates)
    {
        sum += r;
        sumSq += r * r;
    }
    double fairness = (sumSq > 0) ? (sum * sum) / (rates.size() * sumSq) : 1.0;

    double backlog = g_relay ? static_cast<double>(g_relay->TotalBacklog()) : 0.0;

    *ofs << now << "," << agg << "," << g_linkBps << "," << qDelay << "," << fairness << ","
         << backlog;
    for (double r : rates)
    {
        *ofs << "," << r;
    }
    for (size_t i = 0; i < g_rxBytes.size(); i++)
    {
        *ofs << ",0"; // no carrying capacity in the plain baselines
    }
    *ofs << "\n";

    Simulator::Schedule(Seconds(step), &LogInterval, ofs, step);
}

int
main(int argc, char* argv[])
{
    uint32_t numFlows = 5;
    double simTime = 3.0;
    double stagger = 0.2;
    double nomBps = 1.0e9;
    std::string accessRate = "10Gbps";
    std::string accessDelay = "0.5ms";
    std::string bottleneckDelay = "0.5ms";
    double logStep = 0.001;
    uint32_t segSize = 1448;
    uint32_t redMinPkts = 1;
    uint32_t redMaxPkts = 100;
    double redQw = 0.05;
    uint32_t bufPkts = 1666;
    std::string tcpType = "cubic";   // cubic | bbr
    std::string relayMode = "split"; // none (end-to-end) | split
    uint32_t relayBufKB = 256;       // split-relay per-flow app buffer
    uint32_t relayRcvKB = 256;       // split-relay per-flow upstream RX socket buffer
    uint32_t relaySndKB = 512;       // split-relay per-flow downstream TX socket buffer
    double blkStart = 0.0;
    double blkDur = 0.1;
    double blkBps = 1.0e8;
    uint64_t seed = 42;
    std::string scenario = "single"; // single | stochastic
    double lambda = 1.0;
    double durationMean = 0.010;
    double durationJitter = 0.005;
    double warmup = 1.0;
    std::string outputFile = "results/chain2/split.csv";

    CommandLine cmd;
    cmd.AddValue("numFlows", "Number of flows", numFlows);
    cmd.AddValue("simTime", "Simulation time (s)", simTime);
    cmd.AddValue("stagger", "Flow start stagger (s)", stagger);
    cmd.AddValue("nomBps", "Bottleneck capacity (bps)", nomBps);
    cmd.AddValue("bDelay", "Bottleneck link delay", bottleneckDelay);
    cmd.AddValue("aDelay", "Access link delay", accessDelay);
    cmd.AddValue("redMinPkts", "RED min threshold (packets)", redMinPkts);
    cmd.AddValue("redMaxPkts", "RED max threshold (packets)", redMaxPkts);
    cmd.AddValue("qw", "RED qAvg weight", redQw);
    cmd.AddValue("bufPkts", "Bottleneck buffer (packets)", bufPkts);
    cmd.AddValue("tcp", "cubic | bbr", tcpType);
    cmd.AddValue("relayMode", "none (end-to-end) | split", relayMode);
    cmd.AddValue("relayBufKB", "Split relay per-flow app buffer (KB)", relayBufKB);
    cmd.AddValue("relayRcvKB", "Split relay per-flow upstream RX buffer (KB)", relayRcvKB);
    cmd.AddValue("relaySndKB", "Split relay per-flow downstream TX buffer (KB)", relaySndKB);
    cmd.AddValue("blkStart", "Blockage start (s); 0 = none", blkStart);
    cmd.AddValue("blkDur", "Blockage duration (s)", blkDur);
    cmd.AddValue("blkBps", "Blocked capacity (bps)", blkBps);
    cmd.AddValue("seed", "Schedule seed", seed);
    cmd.AddValue("scenario", "single | stochastic", scenario);
    cmd.AddValue("lambda", "Blockage arrivals (events/s)", lambda);
    cmd.AddValue("durationMean", "Mean blockage duration (s)", durationMean);
    cmd.AddValue("durationJitter", "Duration half-width (s)", durationJitter);
    cmd.AddValue("warmup", "No blockage before (s)", warmup);
    cmd.AddValue("output", "Output CSV", outputFile);
    cmd.Parse(argc, argv);

    EnsureParentDir(outputFile);
    g_rxBytes.assign(numFlows, 0);
    g_rxBytesPrev.assign(numFlows, 0);
    g_linkBps = nomBps;

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(segSize));
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(64 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(64 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocketBase::UseEcn", StringValue("On"));
    Config::SetDefault("ns3::TcpSocket::DelAckCount", UintegerValue(1));

    if (tcpType == "bbr")
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TcpBbr::GetTypeId()));
    }
    else
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TcpCubic::GetTypeId()));
    }

    NodeContainer nodes;
    nodes.Create(3); // 0 = senders, 1 = relay, 2 = sink

    InternetStackHelper internet;
    internet.Install(nodes);

    PointToPointHelper p2pAccess;
    p2pAccess.SetDeviceAttribute("DataRate", StringValue(accessRate));
    p2pAccess.SetChannelAttribute("Delay", StringValue(accessDelay));
    NetDeviceContainer devAccess = p2pAccess.Install(nodes.Get(0), nodes.Get(1));

    PointToPointHelper p2pBottle;
    p2pBottle.SetDeviceAttribute("DataRate",
                                 DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    p2pBottle.SetChannelAttribute("Delay", StringValue(bottleneckDelay));
    NetDeviceContainer devBottle = p2pBottle.Install(nodes.Get(1), nodes.Get(2));

    TrafficControlHelper tch;
    tch.SetRootQueueDisc("ns3::RedQueueDisc",
                         "MinTh", DoubleValue(redMinPkts),
                         "MaxTh", DoubleValue(redMaxPkts),
                         "MeanPktSize", UintegerValue(segSize),
                         "MaxSize",
                         QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, bufPkts)),
                         "LinkBandwidth",
                         DataRateValue(DataRate(static_cast<uint64_t>(nomBps))),
                         "LinkDelay", StringValue(bottleneckDelay),
                         "UseEcn", BooleanValue(true),
                         "UseHardDrop", BooleanValue(false),
                         "Gentle", BooleanValue(false),
                         "QW", DoubleValue(redQw),
                         "LInterm", DoubleValue(1.0));
    QueueDiscContainer qdiscs = tch.Install(devBottle.Get(0));
    g_redQ = qdiscs.Get(0);
    g_bottleDev = DynamicCast<PointToPointNetDevice>(devBottle.Get(0));

    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer ifAccess = ipv4.Assign(devAccess);
    ipv4.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer ifBottle = ipv4.Assign(devBottle);
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    Ipv4Address relayIp = ifAccess.GetAddress(1);
    Ipv4Address sinkIp = ifBottle.GetAddress(1);
    const uint16_t relayPort = 7000;
    const uint16_t sinkBasePort = 9000;

    // Per-flow sinks on node 2.
    for (uint32_t f = 0; f < numFlows; f++)
    {
        PacketSinkHelper sink("ns3::TcpSocketFactory",
                              InetSocketAddress(Ipv4Address::GetAny(),
                                                static_cast<uint16_t>(sinkBasePort + f)));
        ApplicationContainer apps = sink.Install(nodes.Get(2));
        apps.Start(Seconds(0.0));
        apps.Stop(Seconds(simTime + 0.05));
        apps.Get(0)->TraceConnectWithoutContext("Rx", MakeBoundCallback(&SinkRx, f));
    }

    if (relayMode == "split")
    {
        Ptr<PlainRelayApp> relay = CreateObject<PlainRelayApp>();
        relay->Configure(relayPort, sinkIp, sinkBasePort, relayBufKB * 1024, segSize,
                         relayRcvKB * 1024, relaySndKB * 1024);
        nodes.Get(1)->AddApplication(relay);
        relay->SetStartTime(Seconds(0.0));
        relay->SetStopTime(Seconds(simTime + 0.05));
        g_relay = relay;

        for (uint32_t f = 0; f < numFlows; f++)
        {
            BulkSendHelper sender("ns3::TcpSocketFactory",
                                  InetSocketAddress(relayIp, relayPort));
            sender.SetAttribute("MaxBytes", UintegerValue(0));
            sender.SetAttribute("SendSize", UintegerValue(segSize));
            ApplicationContainer apps = sender.Install(nodes.Get(0));
            apps.Start(Seconds(0.01 + stagger * f));
            apps.Stop(Seconds(simTime));
        }
    }
    else
    {
        // End-to-end: senders connect straight to the per-flow sinks.
        for (uint32_t f = 0; f < numFlows; f++)
        {
            BulkSendHelper sender("ns3::TcpSocketFactory",
                                  InetSocketAddress(sinkIp,
                                                    static_cast<uint16_t>(sinkBasePort + f)));
            sender.SetAttribute("MaxBytes", UintegerValue(0));
            sender.SetAttribute("SendSize", UintegerValue(segSize));
            ApplicationContainer apps = sender.Install(nodes.Get(0));
            apps.Start(Seconds(0.01 + stagger * f));
            apps.Stop(Seconds(simTime));
        }
    }

    std::ofstream ofs(outputFile);
    ofs << "time,aggregate_rate,link_capacity,queue_delay,fairness,relay_backlog";
    for (uint32_t f = 0; f < numFlows; f++)
    {
        ofs << ",flow" << f << "_rate";
    }
    for (uint32_t f = 0; f < numFlows; f++)
    {
        ofs << ",flow" << f << "_k";
    }
    ofs << "\n";
    Simulator::Schedule(Seconds(logStep), &LogInterval, &ofs, logStep);

    std::vector<BlockageEvent> events;
    if (scenario == "stochastic")
    {
        events =
            MakeStochasticSchedule(seed, simTime, lambda, warmup, durationMean, durationJitter);
    }
    else if (blkStart > 0.0)
    {
        events.push_back({blkStart, blkDur});
    }
    for (const auto& ev : events)
    {
        Simulator::Schedule(Seconds(ev.start), &SetPhyRate, blkBps);
        Simulator::Schedule(Seconds(ev.start + ev.duration), &SetPhyRate, nomBps);
    }

    std::cout << "ton-split-chain flows=" << numFlows << " tcp=" << tcpType
              << " relayMode=" << relayMode << " events=" << events.size()
              << " output=" << outputFile << "\n";

    Simulator::Stop(Seconds(simTime + 0.1));
    Simulator::Run();
    Simulator::Destroy();
    ofs.close();
    std::cout << "Done. Wrote " << outputFile << "\n";
    return 0;
}
