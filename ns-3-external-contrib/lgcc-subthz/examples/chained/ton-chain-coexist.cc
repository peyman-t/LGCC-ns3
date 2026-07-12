// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * ton-chain-coexist: chained-LGCC flows sharing the wireless bottleneck with
 * end-to-end cross traffic (CUBIC or BBR), plus flow churn.
 *
 *                    n3 (cross senders)
 *                      \ 10G/0.5ms
 *   n0 senders --10G/0.5ms-- n1 relay --nomBps RED|proxy-- n2 --10G/0.1ms-- n4 (cross sinks)
 *                                                            \ LGCC sinks
 *
 * LGCC flows: n0 -> LgccRelayApp(n1) -> per-flow LGCC connections -> sinks on n2
 *             (carrying capacity in-band in rwnd, exactly as in ton-lgcc-chain).
 * Cross flows: n3 -> n4 end-to-end (TcpCubic/TcpBbr via per-node SocketType),
 *             routed through the same bottleneck queue.
 *
 * Churn (LGCC class): with --churnStop t>0, the upper half of the LGCC flows
 * stops at t, t+stagger, ...; with --churnJoin t>0, --joinFlows J extra LGCC
 * flows join at t, t+stagger, ...  The proxy marking's active-flow set adapts
 * by itself (50 ms activity timeout), so this measures re-equilibration of the
 * dual marking equilibrium under arrivals and departures.
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/lgcc-proxy-queue-disc.h"
#include "ns3/lgcc-subthz-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <fstream>
#include <random>
#include <sys/stat.h>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("TonChainCoexist");

static std::vector<uint64_t> g_rxLgcc;
static std::vector<uint64_t> g_rxLgccPrev;
static std::vector<uint64_t> g_rxCross;
static std::vector<uint64_t> g_rxCrossPrev;
static Ptr<QueueDisc> g_redQ;
static Ptr<LgccRelayApp> g_relay;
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

static void
SetRelayClamp(double bps)
{
    if (g_relay)
    {
        g_relay->SetDownLinkRate(bps);
    }
}

struct BlockageEvent
{
    double start;
    double duration;
};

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

static void
LgccRx(uint32_t idx, Ptr<const Packet> p, const Address&)
{
    g_rxLgcc[idx] += p->GetSize();
}

static void
CrossRx(uint32_t idx, Ptr<const Packet> p, const Address&)
{
    g_rxCross[idx] += p->GetSize();
}

static double
Jain(const std::vector<double>& rates, bool activeOnly)
{
    double sum = 0;
    double sumSq = 0;
    uint32_t n = 0;
    for (double r : rates)
    {
        if (activeOnly && r <= 1e6) // ignore flows below 1 Mb/s (inactive)
        {
            continue;
        }
        sum += r;
        sumSq += r * r;
        n++;
    }
    return (sumSq > 0 && n > 0) ? (sum * sum) / (n * sumSq) : 1.0;
}

static void
LogInterval(std::ofstream* ofs, double step)
{
    double now = Simulator::Now().GetSeconds();
    std::vector<double> lg(g_rxLgcc.size(), 0.0);
    std::vector<double> cr(g_rxCross.size(), 0.0);
    double aggL = 0;
    double aggC = 0;
    for (size_t i = 0; i < g_rxLgcc.size(); i++)
    {
        lg[i] = (g_rxLgcc[i] - g_rxLgccPrev[i]) * 8.0 / step;
        g_rxLgccPrev[i] = g_rxLgcc[i];
        aggL += lg[i];
    }
    for (size_t i = 0; i < g_rxCross.size(); i++)
    {
        cr[i] = (g_rxCross[i] - g_rxCrossPrev[i]) * 8.0 / step;
        g_rxCrossPrev[i] = g_rxCross[i];
        aggC += cr[i];
    }

    double qDelay = g_redQ ? g_redQ->GetNBytes() * 8.0 / g_linkBps : 0.0;

    std::vector<double> all = lg;
    all.insert(all.end(), cr.begin(), cr.end());

    *ofs << now << "," << aggL << "," << aggC << "," << g_linkBps << "," << qDelay << ","
         << Jain(lg, true) << "," << Jain(cr, true) << "," << Jain(all, true);
    for (double r : lg)
    {
        *ofs << "," << r;
    }
    for (double r : cr)
    {
        *ofs << "," << r;
    }
    *ofs << "\n";

    Simulator::Schedule(Seconds(step), &LogInterval, ofs, step);
}

int
main(int argc, char* argv[])
{
    uint32_t numFlows = 5;   // LGCC flows started at t=0.01+stagger*f
    uint32_t joinFlows = 0;  // extra LGCC flows joining at churnJoin
    uint32_t crossFlows = 0; // end-to-end cross flows
    std::string crossTcp = "cubic";
    double simTime = 3.0;
    double stagger = 0.2;
    double nomBps = 1.0e9;
    std::string accessDelay = "0.5ms";
    std::string bottleneckDelay = "0.5ms";
    double logStep = 0.001;
    uint32_t segSize = 1448;
    double phi1 = 10.0;
    double phi2 = 5.0;
    double alphaEwma = 0.2;
    double gammaInit = 0.30;
    double gammaConv = 0.05;
    double backoff = 0.7;
    std::string lgccMethod = "PrimalDual";
    double dropThresh = 0.5;
    bool adaptiveGamma = true;
    uint32_t redMinPkts = 1;
    uint32_t redMaxPkts = 100;
    double redQw = 0.05;
    uint32_t bufPkts = 1666;
    std::string queueType = "proxy"; // proxy | red
    double initCapBps = 10e6;
    double feedbackMs = 1.0;
    double blkStart = 0.0;
    double blkDur = 0.1;
    double blkBps = 1.0e8;
    uint64_t seed = 42;
    std::string scenario = "single"; // single | stochastic
    double lambda = 1.0;
    double durationMean = 0.010;
    double durationJitter = 0.005;
    double warmup = 1.0;
    double churnStop = 0.0; // >0: upper half of LGCC flows stop at this time
    double churnJoin = 0.0; // >0: joinFlows extra LGCC flows join at this time
    std::string outputFile = "results/chain2/coexist.csv";

    CommandLine cmd;
    cmd.AddValue("numFlows", "LGCC flows", numFlows);
    cmd.AddValue("joinFlows", "Extra LGCC flows joining at churnJoin", joinFlows);
    cmd.AddValue("crossFlows", "End-to-end cross flows", crossFlows);
    cmd.AddValue("crossTcp", "cubic | bbr for cross flows", crossTcp);
    cmd.AddValue("simTime", "Simulation time (s)", simTime);
    cmd.AddValue("stagger", "Flow start stagger (s)", stagger);
    cmd.AddValue("nomBps", "Bottleneck capacity (bps)", nomBps);
    cmd.AddValue("bDelay", "Bottleneck link delay", bottleneckDelay);
    cmd.AddValue("phi1", "LGC base phi_1", phi1);
    cmd.AddValue("phi2", "Deflation base phi_2", phi2);
    cmd.AddValue("alpha", "p_hat EWMA alpha", alphaEwma);
    cmd.AddValue("gammaInit", "Initial step size", gammaInit);
    cmd.AddValue("gammaConv", "Converged step size", gammaConv);
    cmd.AddValue("backoff", "Per-update backoff bound", backoff);
    cmd.AddValue("method", "Primal | Dual1 | Dual2 | PrimalDual", lgccMethod);
    cmd.AddValue("dropThresh", "PrimalDual sudden-drop threshold", dropThresh);
    cmd.AddValue("adaptiveGamma", "Adaptive gamma", adaptiveGamma);
    cmd.AddValue("redMinPkts", "RED min threshold (packets)", redMinPkts);
    cmd.AddValue("redMaxPkts", "RED max threshold (packets)", redMaxPkts);
    cmd.AddValue("qw", "RED qAvg weight", redQw);
    cmd.AddValue("queue", "Bottleneck AQM: proxy | red", queueType);
    cmd.AddValue("bufPkts", "Bottleneck buffer (packets)", bufPkts);
    cmd.AddValue("initCap", "Relay bootstrap capacity (bps)", initCapBps);
    cmd.AddValue("feedbackMs", "Relay feedback period (ms)", feedbackMs);
    cmd.AddValue("blkStart", "Blockage start (s); 0 = none", blkStart);
    cmd.AddValue("blkDur", "Blockage duration (s)", blkDur);
    cmd.AddValue("blkBps", "Blocked capacity (bps)", blkBps);
    cmd.AddValue("seed", "Schedule seed", seed);
    cmd.AddValue("scenario", "single | stochastic", scenario);
    cmd.AddValue("lambda", "Blockage arrivals (events/s)", lambda);
    cmd.AddValue("durationMean", "Mean blockage duration (s)", durationMean);
    cmd.AddValue("durationJitter", "Duration half-width (s)", durationJitter);
    cmd.AddValue("warmup", "No blockage before (s)", warmup);
    cmd.AddValue("churnStop", "Upper half of LGCC flows stop at this time (0=off)", churnStop);
    cmd.AddValue("churnJoin", "joinFlows extra LGCC flows join at this time (0=off)", churnJoin);
    cmd.AddValue("output", "Output CSV", outputFile);
    cmd.Parse(argc, argv);

    EnsureParentDir(outputFile);
    const uint32_t totalLgcc = numFlows + (churnJoin > 0.0 ? joinFlows : 0);
    g_rxLgcc.assign(totalLgcc, 0);
    g_rxLgccPrev.assign(totalLgcc, 0);
    g_rxCross.assign(crossFlows, 0);
    g_rxCrossPrev.assign(crossFlows, 0);
    g_linkBps = nomBps;

    TcpLgccLoop::SetGlobalCarryingCapacity(0.0);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(segSize));
    // 1 MB send buffers: far above the in-flight need (rates are pacing- and
    // rwnd-limited well below buffer limits) but small enough that a stopped
    // sender's drain tail is ~25 ms -- required for meaningful churn timing.
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(1 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(256 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocketBase::UseEcn", StringValue("On"));
    Config::SetDefault("ns3::TcpSocket::DelAckCount", UintegerValue(1));

    Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpLgccLoop::GetTypeId()));
    Config::SetDefault("ns3::TcpLgccLoop::LinkRateBps", DoubleValue(nomBps));
    Config::SetDefault("ns3::TcpLgccLoop::Phi1", DoubleValue(phi1));
    Config::SetDefault("ns3::TcpLgccLoop::Phi2", DoubleValue(phi2));
    Config::SetDefault("ns3::TcpLgccLoop::AlphaEwma", DoubleValue(alphaEwma));
    Config::SetDefault("ns3::TcpLgccLoop::GammaInit", DoubleValue(gammaInit));
    Config::SetDefault("ns3::TcpLgccLoop::GammaConv", DoubleValue(gammaConv));
    Config::SetDefault("ns3::TcpLgccLoop::MaxBackoffFactor", DoubleValue(backoff));
    Config::SetDefault("ns3::TcpLgccLoop::Method", StringValue(lgccMethod));
    Config::SetDefault("ns3::TcpLgccLoop::SuddenDropThresh", DoubleValue(dropThresh));
    Config::SetDefault("ns3::TcpLgccLoop::AdaptiveGamma", BooleanValue(adaptiveGamma));
    Config::SetDefault("ns3::TcpLgccLoop::InitCwnd", UintegerValue(2));
    Config::SetDefault("ns3::TcpLgccLoop::UsePacing", BooleanValue(true));
    Config::SetDefault("ns3::TcpLgccLoop::UseRwndCap", BooleanValue(true));

    NodeContainer nodes;
    nodes.Create(5); // 0 senders, 1 relay, 2 sink-side router+LGCC sinks, 3 cross senders, 4 cross sinks

    InternetStackHelper internet;
    internet.Install(nodes);

    // Cross-traffic nodes use standard TCP (per-node SocketType override).
    TypeId crossTid = (crossTcp == "bbr") ? TcpBbr::GetTypeId() : TcpCubic::GetTypeId();
    for (uint32_t n : {3u, 4u})
    {
        Ptr<TcpL4Protocol> l4 = nodes.Get(n)->GetObject<TcpL4Protocol>();
        l4->SetAttribute("SocketType", TypeIdValue(crossTid));
    }

    PointToPointHelper p2pAccess;
    p2pAccess.SetDeviceAttribute("DataRate", StringValue("10Gbps"));
    p2pAccess.SetChannelAttribute("Delay", StringValue(accessDelay));
    NetDeviceContainer devAccess = p2pAccess.Install(nodes.Get(0), nodes.Get(1));
    NetDeviceContainer devCrossIn = p2pAccess.Install(nodes.Get(3), nodes.Get(1));

    PointToPointHelper p2pBottle;
    p2pBottle.SetDeviceAttribute("DataRate",
                                 DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    p2pBottle.SetChannelAttribute("Delay", StringValue(bottleneckDelay));
    NetDeviceContainer devBottle = p2pBottle.Install(nodes.Get(1), nodes.Get(2));

    PointToPointHelper p2pOut;
    p2pOut.SetDeviceAttribute("DataRate", StringValue("10Gbps"));
    p2pOut.SetChannelAttribute("Delay", StringValue("0.1ms"));
    NetDeviceContainer devCrossOut = p2pOut.Install(nodes.Get(2), nodes.Get(4));

    TrafficControlHelper tch;
    if (queueType == "proxy")
    {
        tch.SetRootQueueDisc("ns3::LgccProxyQueueDisc",
                             "MaxSize",
                             QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, bufPkts)),
                             "Phi1", DoubleValue(phi1),
                             "Phi2", DoubleValue(phi2),
                             "MarkThresholdBytes",
                             DoubleValue(static_cast<double>(50 * segSize)),
                             "QueueTermScale", DoubleValue(20.0));
    }
    else
    {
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
    }
    QueueDiscContainer qdiscs = tch.Install(devBottle.Get(0));
    g_redQ = qdiscs.Get(0);
    g_bottleDev = DynamicCast<PointToPointNetDevice>(devBottle.Get(0));

    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer ifAccess = ipv4.Assign(devAccess);
    ipv4.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer ifBottle = ipv4.Assign(devBottle);
    ipv4.SetBase("10.1.3.0", "255.255.255.0");
    Ipv4InterfaceContainer ifCrossIn = ipv4.Assign(devCrossIn);
    ipv4.SetBase("10.1.4.0", "255.255.255.0");
    Ipv4InterfaceContainer ifCrossOut = ipv4.Assign(devCrossOut);
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    Ipv4Address relayIp = ifAccess.GetAddress(1);
    Ipv4Address sinkIp = ifBottle.GetAddress(1);
    Ipv4Address crossSinkIp = ifCrossOut.GetAddress(1);

    const uint16_t relayPort = 7000;
    const uint16_t sinkBasePort = 9000;
    const uint16_t crossBasePort = 9500;

    Ptr<LgccRelayApp> relay = CreateObject<LgccRelayApp>();
    relay->SetAttribute("LocalPort", UintegerValue(relayPort));
    relay->SetAttribute("SinkAddress", Ipv4AddressValue(sinkIp));
    relay->SetAttribute("SinkBasePort", UintegerValue(sinkBasePort));
    relay->SetAttribute("DownLinkRateBps", DoubleValue(nomBps));
    relay->SetAttribute("InitCapBps", DoubleValue(initCapBps));
    relay->SetAttribute("Interval", TimeValue(MilliSeconds(feedbackMs)));
    nodes.Get(1)->AddApplication(relay);
    relay->SetStartTime(Seconds(0.0));
    relay->SetStopTime(Seconds(simTime + 0.05));
    g_relay = relay;

    // LGCC sinks on node 2 (base flows + joiners).
    for (uint32_t f = 0; f < totalLgcc; f++)
    {
        PacketSinkHelper sink("ns3::TcpSocketFactory",
                              InetSocketAddress(Ipv4Address::GetAny(),
                                                static_cast<uint16_t>(sinkBasePort + f)));
        ApplicationContainer apps = sink.Install(nodes.Get(2));
        apps.Start(Seconds(0.0));
        apps.Stop(Seconds(simTime + 0.05));
        apps.Get(0)->TraceConnectWithoutContext("Rx", MakeBoundCallback(&LgccRx, f));
    }

    // LGCC senders on node 0 (with optional churn: upper half stops early).
    for (uint32_t f = 0; f < numFlows; f++)
    {
        BulkSendHelper sender("ns3::TcpSocketFactory", InetSocketAddress(relayIp, relayPort));
        sender.SetAttribute("MaxBytes", UintegerValue(0));
        sender.SetAttribute("SendSize", UintegerValue(segSize));
        ApplicationContainer apps = sender.Install(nodes.Get(0));
        apps.Start(Seconds(0.01 + stagger * f));
        double tStop = simTime;
        if (churnStop > 0.0 && f >= numFlows / 2)
        {
            tStop = std::min(simTime, churnStop + stagger * (f - numFlows / 2));
        }
        apps.Stop(Seconds(tStop));
    }
    // Joiners.
    if (churnJoin > 0.0)
    {
        for (uint32_t j = 0; j < joinFlows; j++)
        {
            BulkSendHelper sender("ns3::TcpSocketFactory",
                                  InetSocketAddress(relayIp, relayPort));
            sender.SetAttribute("MaxBytes", UintegerValue(0));
            sender.SetAttribute("SendSize", UintegerValue(segSize));
            ApplicationContainer apps = sender.Install(nodes.Get(0));
            apps.Start(Seconds(churnJoin + stagger * j));
            apps.Stop(Seconds(simTime));
        }
    }

    // Cross flows n3 -> n4 (end-to-end, standard TCP).
    for (uint32_t c = 0; c < crossFlows; c++)
    {
        PacketSinkHelper sink("ns3::TcpSocketFactory",
                              InetSocketAddress(Ipv4Address::GetAny(),
                                                static_cast<uint16_t>(crossBasePort + c)));
        ApplicationContainer sapps = sink.Install(nodes.Get(4));
        sapps.Start(Seconds(0.0));
        sapps.Stop(Seconds(simTime + 0.05));
        sapps.Get(0)->TraceConnectWithoutContext("Rx", MakeBoundCallback(&CrossRx, c));

        BulkSendHelper sender("ns3::TcpSocketFactory",
                              InetSocketAddress(crossSinkIp,
                                                static_cast<uint16_t>(crossBasePort + c)));
        sender.SetAttribute("MaxBytes", UintegerValue(0));
        sender.SetAttribute("SendSize", UintegerValue(segSize));
        ApplicationContainer apps = sender.Install(nodes.Get(3));
        apps.Start(Seconds(0.01 + stagger * (c + 0.5)));
        apps.Stop(Seconds(simTime));
    }

    std::ofstream ofs(outputFile);
    ofs << "time,lgcc_rate,cross_rate,link_capacity,queue_delay,jain_lgcc,jain_cross,"
        << "jain_all";
    for (uint32_t f = 0; f < totalLgcc; f++)
    {
        ofs << ",lgcc" << f << "_rate";
    }
    for (uint32_t c = 0; c < crossFlows; c++)
    {
        ofs << ",cross" << c << "_rate";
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
        Simulator::Schedule(Seconds(ev.start), &SetRelayClamp, blkBps);
        Simulator::Schedule(Seconds(ev.start + ev.duration), &SetRelayClamp, nomBps);
    }

    std::cout << "ton-chain-coexist lgcc=" << numFlows << "+" << joinFlows
              << " cross=" << crossFlows << "(" << crossTcp << ") queue=" << queueType
              << " churnStop=" << churnStop << " churnJoin=" << churnJoin
              << " events=" << events.size() << " output=" << outputFile << "\n";

    Simulator::Stop(Seconds(simTime + 0.1));
    Simulator::Run();
    Simulator::Destroy();
    ofs.close();
    std::cout << "Done. Wrote " << outputFile << "\n";
    return 0;
}
