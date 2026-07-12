// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * ton-lgcc-chain3: THREE-loop LGCC chain, packet level.
 *
 *   N senders --10G/0.5ms-- [relay1] --1G/0.5ms-- [relay2] --1G/0.5ms-- sink
 *                                      (proxy mark)          (proxy mark,
 *                                                             blockage here)
 *
 * Loop 1: sender_i -> relay1.   Loop 2: relay1 -> relay2 (one connection per
 * flow).  Loop 3: relay2 -> sink.  Every loop's carrying capacity arrives
 * in-band in the ACK receive window; a capacity change at the LAST (sub-THz)
 * hop cascades upstream hop by hop: relay2's clamp -> loop-3 dual snap ->
 * relay2's rwnd feedback -> loop-2 snap -> relay1's rwnd feedback -> loop-1.
 * Only relay2 (the node at the wireless link) ever needs the predictor.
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
#include <sys/stat.h>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("TonLgccChain3");

static std::vector<uint64_t> g_rxBytes;
static std::vector<uint64_t> g_rxBytesPrev;
static Ptr<QueueDisc> g_q1;
static Ptr<QueueDisc> g_q2;
static Ptr<LgccRelayApp> g_relay1;
static Ptr<LgccRelayApp> g_relay2;
static Ptr<PointToPointNetDevice> g_lastDev;
static double g_linkBps = 1e9;
static Ptr<BlockagePredictor> g_predictor;
static Ptr<SubThzChannel> g_predictorChannel;
static double g_pLos = 1.0;
static bool g_predictorActive = false;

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
SinkRx(uint32_t idx, Ptr<const Packet> p, const Address&)
{
    g_rxBytes[idx] += p->GetSize();
}

static void
SetPhyRate(double bps)
{
    g_linkBps = bps;
    if (g_lastDev)
    {
        g_lastDev->SetAttribute("DataRate",
                                DataRateValue(DataRate(static_cast<uint64_t>(bps))));
    }
}

static void
SetRelay2Clamp(double bps)
{
    if (g_relay2)
    {
        g_relay2->SetDownLinkRate(bps);
    }
}

static void
PredictorUpdate(double dt,
                double simTime,
                double threshold,
                double hysteresis,
                double blkBps,
                double nomBps)
{
    if (g_predictor && g_predictorChannel)
    {
        const double now = Simulator::Now().GetSeconds();
        g_predictorChannel->FluidStep(now, dt);
        auto obs = g_predictorChannel->GetBeamState();
        g_predictor->AddObservation(obs);

        if (g_predictor->GetHistorySize() >= BlockagePredictor::WINDOW_LEN)
        {
            g_pLos = g_predictor->Predict();
            const double releaseThreshold = std::min(1.0, threshold + hysteresis);
            const bool shouldDrain =
                g_predictorActive ? (g_pLos < releaseThreshold) : (g_pLos < threshold);

            // 3-sample debounce; see ton-lgcc-chain.cc.
            static int drainStreak = 0;
            static int clearStreak = 0;
            if (shouldDrain)
            {
                drainStreak++;
                clearStreak = 0;
            }
            else
            {
                clearStreak++;
                drainStreak = 0;
            }

            if (drainStreak >= 3 && !g_predictorActive)
            {
                SetRelay2Clamp(blkBps);
                g_predictorActive = true;
            }
            else if (clearStreak >= 3 && g_predictorActive && obs.rsrpNorm > 0.55)
            {
                SetRelay2Clamp(nomBps);
                g_predictorActive = false;
            }
        }
        else
        {
            g_pLos = 1.0;
        }
    }

    if (Simulator::Now().GetSeconds() + dt <= simTime)
    {
        Simulator::Schedule(Seconds(dt), &PredictorUpdate, dt, simTime, threshold,
                            hysteresis, blkBps, nomBps);
    }
}

static Ptr<SubThzChannel>
MakeObservationChannel(double blkStart, double blkDur, uint64_t seed)
{
    auto params = SubThzChannelParams::Default140GHz();
    params.deterministicBlockage = true;
    params.blockageTimes.clear();
    params.blockageTimes.push_back(blkStart);
    params.blockageDurationS = blkDur;
    params.blockageRampS = 0.00025;
    params.blockedRateFraction = 0.1;
    Ptr<SubThzChannel> channel = CreateObject<SubThzChannel>();
    channel->Initialize(params, seed);
    return channel;
}

static void
LogInterval(std::ofstream* ofs, double step, double nomBps)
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

    double q1 = g_q1 ? g_q1->GetNBytes() * 8.0 / nomBps : 0;
    double q2 = g_q2 ? g_q2->GetNBytes() * 8.0 / g_linkBps : 0;

    double sum = 0;
    double sumSq = 0;
    for (double r : rates)
    {
        sum += r;
        sumSq += r * r;
    }
    double fairness = (sumSq > 0) ? (sum * sum) / (rates.size() * sumSq) : 1.0;

    std::vector<LgccRelayApp::FlowDiag> fd1;
    std::vector<LgccRelayApp::FlowDiag> fd2;
    if (g_relay1)
    {
        g_relay1->GetFlowDiag(fd1);
    }
    if (g_relay2)
    {
        g_relay2->GetFlowDiag(fd2);
    }
    double b1 = 0;
    double b2 = 0;
    for (const auto& d : fd1)
    {
        b1 += static_cast<double>(d.backlogBytes);
    }
    for (const auto& d : fd2)
    {
        b2 += static_cast<double>(d.backlogBytes);
    }

    *ofs << now << "," << agg << "," << g_linkBps << "," << q1 << "," << q2 << ","
         << fairness << "," << b1 << "," << b2;
    for (double r : rates)
    {
        *ofs << "," << r;
    }
    for (size_t i = 0; i < g_rxBytes.size(); i++)
    {
        *ofs << "," << ((i < fd1.size()) ? fd1[i].advCapBps : 0.0);
    }
    for (size_t i = 0; i < g_rxBytes.size(); i++)
    {
        *ofs << "," << ((i < fd2.size()) ? fd2[i].advCapBps : 0.0);
    }
    *ofs << "\n";

    Simulator::Schedule(Seconds(step), &LogInterval, ofs, step, nomBps);
}

int
main(int argc, char* argv[])
{
    uint32_t numFlows = 5;
    double simTime = 3.0;
    double stagger = 0.2;
    double nomBps = 1.0e9;
    double logStep = 0.001;
    uint32_t segSize = 1448;
    double phi1 = 10.0;
    double phi2 = 5.0;
    double alphaEwma = 0.2;
    double gammaInit = 0.30;
    double gammaConv = 0.05;
    double backoff = 0.7;
    bool appLimitedGuard = true;
    bool deterministicMarking = false;
    std::string lgccMethod = "PrimalDual";
    uint32_t bufPkts = 1666;
    double initCapBps = 10e6;
    double feedbackMs = 1.0;
    double blkStart = 0.0;
    double blkDur = 0.1;
    double blkBps = 1.0e8;
    std::string mode = "reactive"; // reactive | learned
    std::string gruWeights = "../ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt";
    double predictorDt = 0.0001;
    double predictorThreshold = 0.50;
    double predictorHysteresis = 0.05;
    uint64_t seed = 42;
    std::string outputFile = "results/chain3/chain3.csv";
    std::string diagFile;

    CommandLine cmd;
    cmd.AddValue("numFlows", "Number of flows", numFlows);
    cmd.AddValue("simTime", "Simulation time (s)", simTime);
    cmd.AddValue("stagger", "Flow start stagger (s)", stagger);
    cmd.AddValue("nomBps", "Link capacity (bps)", nomBps);
    cmd.AddValue("phi1", "LGC base phi_1", phi1);
    cmd.AddValue("phi2", "Deflation base phi_2", phi2);
    cmd.AddValue("alpha", "p_hat EWMA alpha", alphaEwma);
    cmd.AddValue("backoff", "Per-update backoff bound", backoff);
    cmd.AddValue("appGuard", "Enable the app-limited growth guard", appLimitedGuard);
    cmd.AddValue("deterministicMarking",
                 "Diagnostic: periodic instead of Bernoulli terminal marks",
                 deterministicMarking);
    cmd.AddValue("method", "Rate method", lgccMethod);
    cmd.AddValue("bufPkts", "Bottleneck buffers (packets)", bufPkts);
    cmd.AddValue("initCap", "Relay bootstrap capacity (bps)", initCapBps);
    cmd.AddValue("feedbackMs", "Relay feedback period (ms)", feedbackMs);
    cmd.AddValue("blkStart", "Blockage start on the LAST hop (s); 0 = none", blkStart);
    cmd.AddValue("blkDur", "Blockage duration (s)", blkDur);
    cmd.AddValue("blkBps", "Blocked capacity (bps)", blkBps);
    cmd.AddValue("mode", "reactive | learned (predictor on relay2)", mode);
    cmd.AddValue("gruWeights", "Trained GRU weights", gruWeights);
    cmd.AddValue("predictorThreshold", "Pre-drain threshold on P(LoS)", predictorThreshold);
    cmd.AddValue("seed", "Observation seed", seed);
    cmd.AddValue("output", "Output CSV", outputFile);
    cmd.AddValue("diag", "Per-RTT sender diagnostic CSV (empty = off)", diagFile);
    cmd.Parse(argc, argv);

    EnsureParentDir(outputFile);
    g_rxBytes.assign(numFlows, 0);
    g_rxBytesPrev.assign(numFlows, 0);
    g_linkBps = nomBps;
    TcpLgccLoop::SetGlobalCarryingCapacity(0.0);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(segSize));
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(64 * 1024 * 1024));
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
    Config::SetDefault("ns3::TcpLgccLoop::AppLimitedGuard", BooleanValue(appLimitedGuard));
    Config::SetDefault("ns3::TcpLgccLoop::Method", StringValue(lgccMethod));
    Config::SetDefault("ns3::TcpLgccLoop::InitCwnd", UintegerValue(2));
    Config::SetDefault("ns3::TcpLgccLoop::UsePacing", BooleanValue(true));
    Config::SetDefault("ns3::TcpLgccLoop::UseRwndCap", BooleanValue(true));

    NodeContainer nodes;
    nodes.Create(4); // 0 senders, 1 relay1, 2 relay2, 3 sink
    InternetStackHelper internet;
    internet.Install(nodes);

    PointToPointHelper acc;
    acc.SetDeviceAttribute("DataRate", StringValue("10Gbps"));
    acc.SetChannelAttribute("Delay", StringValue("0.5ms"));
    NetDeviceContainer dAcc = acc.Install(nodes.Get(0), nodes.Get(1));

    PointToPointHelper mid;
    mid.SetDeviceAttribute("DataRate", DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    mid.SetChannelAttribute("Delay", StringValue("0.5ms"));
    NetDeviceContainer dMid = mid.Install(nodes.Get(1), nodes.Get(2));

    PointToPointHelper last;
    last.SetDeviceAttribute("DataRate", DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    last.SetChannelAttribute("Delay", StringValue("0.5ms"));
    NetDeviceContainer dLast = last.Install(nodes.Get(2), nodes.Get(3));
    g_lastDev = DynamicCast<PointToPointNetDevice>(dLast.Get(0));

    // MID link: plain FIFO (OMNeT++ DropTail between relays).  The per-flow
    // share is already encoded in the rwnd-fed k; equilibrium marking here
    // would impose a share-of-a-share (k*0.2 per hop, compounding down the
    // chain).  Structurally uncongested: sum x2 <= sum k2 <= c.
    TrafficControlHelper tchMid;
    tchMid.SetRootQueueDisc("ns3::FifoQueueDisc",
                            "MaxSize",
                            QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, bufPkts)));
    g_q1 = tchMid.Install(dMid.Get(0)).Get(0);

    // LAST link: relay marking -- flows there carry k = full link (dumb
    // sink) and the fixed-p* discipline produces the fair share.
    TrafficControlHelper tchLast;
    tchLast.SetRootQueueDisc("ns3::LgccProxyQueueDisc",
                             "MaxSize",
                             QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, bufPkts)),
                             "Phi1", DoubleValue(phi1),
                             "Phi2", DoubleValue(phi2),
                             "DeterministicMarking", BooleanValue(deterministicMarking),
                             "MarkThresholdBytes",
                             DoubleValue(static_cast<double>(50 * segSize)),
                             "QueueTermScale", DoubleValue(20.0));
    g_q2 = tchLast.Install(dLast.Get(0)).Get(0);

    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.1.1.0", "255.255.255.0");
    ipv4.Assign(dAcc);
    ipv4.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer ifMid = ipv4.Assign(dMid);
    ipv4.SetBase("10.1.3.0", "255.255.255.0");
    Ipv4InterfaceContainer ifLast = ipv4.Assign(dLast);
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    Ipv4Address relay1Ip = Ipv4Address("10.1.1.2");
    Ipv4Address relay2Ip = ifMid.GetAddress(1);
    Ipv4Address sinkIp = ifLast.GetAddress(1);

    // relay1: loop1 -> loop2, all flows to relay2's single listen port.
    Ptr<LgccRelayApp> r1 = CreateObject<LgccRelayApp>();
    r1->SetAttribute("LocalPort", UintegerValue(7000));
    r1->SetAttribute("SinkAddress", Ipv4AddressValue(relay2Ip));
    r1->SetAttribute("SinkBasePort", UintegerValue(8000));
    r1->SetAttribute("SinkPortStride", UintegerValue(0));
    r1->SetAttribute("DownLinkRateBps", DoubleValue(nomBps));
    r1->SetAttribute("InitCapBps", DoubleValue(initCapBps));
    r1->SetAttribute("Interval", TimeValue(MilliSeconds(feedbackMs)));
    nodes.Get(1)->AddApplication(r1);
    r1->SetStartTime(Seconds(0.0));
    r1->SetStopTime(Seconds(simTime + 0.05));
    g_relay1 = r1;

    // relay2: loop2 -> loop3, per-flow sink ports; predictor lives here.
    Ptr<LgccRelayApp> r2 = CreateObject<LgccRelayApp>();
    r2->SetAttribute("LocalPort", UintegerValue(8000));
    r2->SetAttribute("SinkAddress", Ipv4AddressValue(sinkIp));
    r2->SetAttribute("SinkBasePort", UintegerValue(9000));
    r2->SetAttribute("SinkPortStride", UintegerValue(1));
    r2->SetAttribute("DownLinkRateBps", DoubleValue(nomBps));
    r2->SetAttribute("InitCapBps", DoubleValue(initCapBps));
    r2->SetAttribute("Interval", TimeValue(MilliSeconds(feedbackMs)));
    nodes.Get(2)->AddApplication(r2);
    r2->SetStartTime(Seconds(0.0));
    r2->SetStopTime(Seconds(simTime + 0.05));
    g_relay2 = r2;

    for (uint32_t f = 0; f < numFlows; f++)
    {
        PacketSinkHelper sink("ns3::TcpSocketFactory",
                              InetSocketAddress(Ipv4Address::GetAny(),
                                                static_cast<uint16_t>(9000 + f)));
        ApplicationContainer apps = sink.Install(nodes.Get(3));
        apps.Start(Seconds(0.0));
        apps.Stop(Seconds(simTime + 0.05));
        apps.Get(0)->TraceConnectWithoutContext("Rx", MakeBoundCallback(&SinkRx, f));
    }

    for (uint32_t f = 0; f < numFlows; f++)
    {
        BulkSendHelper sender("ns3::TcpSocketFactory", InetSocketAddress(relay1Ip, 7000));
        sender.SetAttribute("MaxBytes", UintegerValue(0));
        sender.SetAttribute("SendSize", UintegerValue(segSize));
        ApplicationContainer apps = sender.Install(nodes.Get(0));
        apps.Start(Seconds(0.01 + stagger * f));
        apps.Stop(Seconds(simTime));
    }

    // Optional per-RTT diagnostics from all three loops.  Terminal-loop rows
    // are identified during analysis by their near-full-link carrying cap.
    std::ofstream diagOfs;
    if (!diagFile.empty())
    {
        EnsureParentDir(diagFile);
        diagOfs.open(diagFile);
        diagOfs << "time,flow,minrtt_ms,rate_mbps,k_mbps,p_hat,calcLoad,gamma,"
                << "window_bytes,app_guard,backoff_guard,"
                << "queue_pkts,queue_markprob\n";
        TcpLgccLoop::SetDiagStream(&diagOfs);
        TcpLgccLoop::SetQueueColumnWriter([](std::ostream& os) {
            double qPkts = g_q2 ? g_q2->GetNPackets() : 0;
            os << qPkts << ",0";
        });
    }

    if (blkStart > 0.0)
    {
        Simulator::Schedule(Seconds(blkStart), &SetPhyRate, blkBps);
        Simulator::Schedule(Seconds(blkStart + blkDur), &SetPhyRate, nomBps);
        if (mode == "learned")
        {
            g_predictor = CreateObject<BlockagePredictor>();
            g_predictor->Initialize(false, seed + 200);
            if (!g_predictor->LoadWeights(gruWeights))
            {
                std::cerr << "Could not load GRU weights\n";
                return 1;
            }
            g_predictorChannel = MakeObservationChannel(blkStart, blkDur, seed + 300);
            Simulator::Schedule(Seconds(0.0), &PredictorUpdate, predictorDt, simTime,
                                predictorThreshold, predictorHysteresis, blkBps, nomBps);
        }
        else
        {
            Simulator::Schedule(Seconds(blkStart), &SetRelay2Clamp, blkBps);
            Simulator::Schedule(Seconds(blkStart + blkDur), &SetRelay2Clamp, nomBps);
        }
    }

    std::ofstream ofs(outputFile);
    ofs << "time,aggregate_rate,link_capacity,q1_delay,q2_delay,fairness,backlog1,backlog2";
    for (uint32_t f = 0; f < numFlows; f++)
    {
        ofs << ",flow" << f << "_rate";
    }
    for (uint32_t f = 0; f < numFlows; f++)
    {
        ofs << ",flow" << f << "_k1";
    }
    for (uint32_t f = 0; f < numFlows; f++)
    {
        ofs << ",flow" << f << "_k2";
    }
    ofs << "\n";
    Simulator::Schedule(Seconds(logStep), &LogInterval, &ofs, logStep, nomBps);

    std::cout << "ToN LGCC 3-loop chain flows=" << numFlows << " mode=" << mode
              << " blkStart=" << blkStart << "\n";
    Simulator::Stop(Seconds(simTime + 0.1));
    Simulator::Run();
    if (diagOfs.is_open())
    {
        TcpLgccLoop::SetDiagStream(nullptr);
    }
    Simulator::Destroy();
    ofs.close();
    if (diagOfs.is_open())
    {
        diagOfs.close();
    }
    std::cout << "Done. Wrote " << outputFile << "\n";
    return 0;
}
