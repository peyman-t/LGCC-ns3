// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * ton-packet-eval.cc
 *
 * Packet-level ns-3 runner for the ToN revision of predictive LGCC.
 * Extends the validated S1 runner with:
 *   - deterministic or stochastic blockage schedules,
 *   - multiple long-lived TCP flows with staggered starts,
 *   - per-flow throughput and Jain fairness logging,
 *   - oracle-predictive, GRU-predictive, sensing, reactive, CUBIC, and BBR modes.
 *
 * Output CSV:
 *   time,aggregate_rate,link_capacity,queue_delay,carrying_capacity,
 *   fairness,blockage,p_los,predictor_active,flow0_rate,...
 */

#include "ns3/applications-module.h"
#include "ns3/blockage-predictor.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/sub-thz-channel.h"
#include "ns3/traffic-control-module.h"
#include "ns3/tcp-lgcc.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("TonPacketEval");

struct BlockageEvent
{
    double start;
    double duration;
};

static std::vector<uint64_t> g_rxBytes;
static double g_peakQueueDelay = 0.0;
static double g_linkCapBps = 1.0e9;
static double g_carryingCapBps = 1.0e9;
static bool g_blocked = false;
static double g_pLos = 1.0;
static bool g_predictorActive = false;
static double g_lgccShareDivisor = 1.0;

static Ptr<PointToPointNetDevice> g_bottleneckDev0;
static Ptr<PointToPointNetDevice> g_bottleneckDev1;
static Ptr<BlockagePredictor> g_predictor;
static Ptr<SubThzChannel> g_predictorChannel;

static void
SinkRxTrace(uint32_t flowId, Ptr<const Packet> pkt, const Address& /*addr*/)
{
    if (flowId < g_rxBytes.size())
    {
        g_rxBytes[flowId] += pkt->GetSize();
    }
}

static void
QueueBytesTrace(uint32_t /*oldVal*/, uint32_t newVal)
{
    if (g_linkCapBps > 0)
    {
        double qd = (static_cast<double>(newVal) * 8.0) / g_linkCapBps;
        g_peakQueueDelay = std::max(g_peakQueueDelay, qd);
    }
}

static double
JainFairness(const std::vector<double>& rates)
{
    double sum = 0.0;
    double sumSq = 0.0;
    uint32_t n = 0;
    for (double r : rates)
    {
        if (r > 1.0)
        {
            sum += r;
            sumSq += r * r;
            n++;
        }
    }
    if (n == 0 || sumSq == 0.0)
    {
        return 0.0;
    }
    return (sum * sum) / (static_cast<double>(n) * sumSq);
}

static void
SetLgccCarryingCap(double aggregateCapBps)
{
    double socketCapBps = aggregateCapBps / std::max(1.0, g_lgccShareDivisor);
    TcpLgcc::SetGlobalCarryingCapacity(socketCapBps);
    g_carryingCapBps = aggregateCapBps;
}

static void
SetBottleneckRate(double rateBps, bool blocked, const std::string& mode)
{
    g_linkCapBps = rateBps;
    g_blocked = blocked;

    DataRate dr(static_cast<uint64_t>(rateBps));
    if (g_bottleneckDev0)
    {
        g_bottleneckDev0->SetDataRate(dr);
    }
    if (g_bottleneckDev1)
    {
        g_bottleneckDev1->SetDataRate(dr);
    }

    if (mode == "lgcc-r")
    {
        SetLgccCarryingCap(rateBps);
    }
}

static void
InjectCarryingCap(double capBps)
{
    SetLgccCarryingCap(capBps);
}

static void
LogInterval(std::ofstream* ofs, double logInterval)
{
    std::vector<double> flowRates;
    flowRates.reserve(g_rxBytes.size());

    double aggregate = 0.0;
    for (uint64_t bytes : g_rxBytes)
    {
        double rate = (bytes * 8.0) / logInterval;
        flowRates.push_back(rate);
        aggregate += rate;
    }

    *ofs << Simulator::Now().GetSeconds() << ","
         << aggregate << ","
         << g_linkCapBps << ","
         << g_peakQueueDelay << ","
         << g_carryingCapBps << ","
         << JainFairness(flowRates) << ","
         << (g_blocked ? 1 : 0) << ","
         << g_pLos << ","
         << (g_predictorActive ? 1 : 0);

    for (double r : flowRates)
    {
        *ofs << "," << r;
    }
    *ofs << "\n";

    std::fill(g_rxBytes.begin(), g_rxBytes.end(), 0);
    g_peakQueueDelay = 0.0;
    Simulator::Schedule(Seconds(logInterval), &LogInterval, ofs, logInterval);
}

static void
EnsureParentDir(const std::string& filePath)
{
    std::size_t pos = filePath.rfind('/');
    if (pos == std::string::npos)
    {
        return;
    }
    std::string dir = filePath.substr(0, pos);
    if (!dir.empty())
    {
        std::string cmd = "mkdir -p '" + dir + "'";
        std::ignore = std::system(cmd.c_str());
    }
}

static std::vector<BlockageEvent>
MakeDeterministicSchedule(double simTime)
{
    std::vector<BlockageEvent> events;
    for (double t : {2.0, 4.0, 6.0})
    {
        if (t + 0.010 < simTime)
        {
            events.push_back({t, 0.010});
        }
    }
    return events;
}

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

static std::vector<BlockageEvent>
MakeRandomSingleSchedule(uint64_t seed,
                         double startMin,
                         double startMax,
                         double meanDuration,
                         double durationJitter,
                         double simTime)
{
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> startDist(startMin, startMax);
    double dMin = std::max(0.001, meanDuration - durationJitter);
    double dMax = std::max(dMin, meanDuration + durationJitter);
    std::uniform_real_distribution<double> durationDist(dMin, dMax);
    double start = startDist(rng);
    double duration = durationDist(rng);
    if (start + duration >= simTime)
    {
        start = std::max(0.02, simTime - duration - 0.1);
    }
    return {{start, duration}};
}

static bool
UsesLgcc(const std::string& mode)
{
    return mode == "lgcc-p" || mode == "oracle" || mode == "lgcc-r" ||
           mode == "sensing" || mode == "learned";
}

static double
PredictiveLead(const std::string& mode, double tau, double /*sensingLead*/, double /*learnedLead*/)
{
    if (mode == "lgcc-p" || mode == "oracle")
    {
        return tau;
    }
    if (mode == "sensing")
    {
        return 0.0;
    }
    if (mode == "learned")
    {
        return 0.0;
    }
    return 0.0;
}

static bool
UsesObservationPredictor(const std::string& mode)
{
    return mode == "sensing" || mode == "learned";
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
        g_predictor->AddObservation(g_predictorChannel->GetBeamState());

        if (g_predictor->GetHistorySize() >= BlockagePredictor::WINDOW_LEN)
        {
            g_pLos = g_predictor->Predict();
            const double releaseThreshold = std::min(1.0, threshold + hysteresis);
            const bool shouldDrain =
                g_predictorActive ? (g_pLos < releaseThreshold) : (g_pLos < threshold);

            if (shouldDrain && !g_predictorActive)
            {
                InjectCarryingCap(blkBps);
                g_predictorActive = true;
            }
            else if (!shouldDrain && g_predictorActive)
            {
                InjectCarryingCap(nomBps);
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
        Simulator::Schedule(Seconds(dt),
                            &PredictorUpdate,
                            dt,
                            simTime,
                            threshold,
                            hysteresis,
                            blkBps,
                            nomBps);
    }
}

static Ptr<SubThzChannel>
CreatePredictorObservationChannel(const std::vector<BlockageEvent>& events,
                                  double durationMean,
                                  uint64_t seed)
{
    auto params = SubThzChannelParams::Default140GHz();
    params.deterministicBlockage = true;
    params.blockageTimes.clear();
    for (const auto& ev : events)
    {
        params.blockageTimes.push_back(ev.start);
    }

    if (events.size() == 1)
    {
        params.blockageDurationS = events.front().duration;
    }
    else if (!events.empty())
    {
        double sum = 0.0;
        for (const auto& ev : events)
        {
            sum += ev.duration;
        }
        params.blockageDurationS = sum / static_cast<double>(events.size());
    }
    else
    {
        params.blockageDurationS = durationMean;
    }
    params.blockageRampS = 0.00025;
    params.blockedRateFraction = 0.1;

    Ptr<SubThzChannel> channel = CreateObject<SubThzChannel>();
    channel->Initialize(params, seed);
    return channel;
}

int
main(int argc, char* argv[])
{
    std::string mode = "lgcc-p";
    std::string scenario = "deterministic";
    std::string outputFile = "results/packet_level_ton/ton_pkt.csv";

    uint32_t numFlows = 1;
    uint64_t seed = 42;
    double simTime = 8.5;
    double warmup = 1.0;
    double stagger = 0.2;
    double nomBps = 1.0e9;
    double blkBps = 1.0e8;
    double logStep = 0.001;
    double tau = 0.005;
    double sensingLead = 0.002;
    double learnedLead = 0.004;
    std::string gruWeights = "../ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt";
    double predictorDt = 0.0001;
    double predictorThreshold = 0.70;
    double predictorHysteresis = 0.05;
    bool shareLgccCap = true;
    double lambda = 1.0;
    double durationMean = 0.010;
    double durationJitter = 0.005;
    double randomStartMin = 1.2;
    double randomStartMax = 2.2;
    uint32_t segSize = 1448;

    CommandLine cmd;
    cmd.AddValue("mode", "lgcc-p/oracle, lgcc-r, sensing, learned, cubic, bbr", mode);
    cmd.AddValue("scenario", "deterministic, stochastic, or random-single", scenario);
    cmd.AddValue("output", "Output CSV path", outputFile);
    cmd.AddValue("numFlows", "Number of long-lived TCP flows", numFlows);
    cmd.AddValue("seed", "Random seed for stochastic schedules", seed);
    cmd.AddValue("simTime", "Simulation time (s)", simTime);
    cmd.AddValue("warmup", "No stochastic blockage before this time (s)", warmup);
    cmd.AddValue("stagger", "Flow start-time stagger (s)", stagger);
    cmd.AddValue("nomBps", "Nominal bottleneck capacity (bps)", nomBps);
    cmd.AddValue("blkBps", "Blocked bottleneck capacity (bps)", blkBps);
    cmd.AddValue("tau", "LGCC-P/oracle prediction horizon (s)", tau);
    cmd.AddValue("sensingLead", "Legacy fixed sensing lead (kept for reproducibility; observation mode uses predictor)", sensingLead);
    cmd.AddValue("learnedLead", "Legacy fixed learned lead (kept for reproducibility; observation mode uses GRU)", learnedLead);
    cmd.AddValue("gruWeights", "Path to trained GRU weights for learned mode", gruWeights);
    cmd.AddValue("predictorDt", "Observation predictor sampling interval (s)", predictorDt);
    cmd.AddValue("predictorThreshold", "Pre-drain threshold on P(LoS)", predictorThreshold);
    cmd.AddValue("predictorHysteresis", "Release hysteresis added to predictorThreshold", predictorHysteresis);
    cmd.AddValue("shareLgccCap", "Divide LGCC carrying capacity and link-rate cap by numFlows", shareLgccCap);
    cmd.AddValue("lambda", "Stochastic blockage arrival rate (events/s)", lambda);
    cmd.AddValue("durationMean", "Mean blockage duration (s)", durationMean);
    cmd.AddValue("durationJitter", "Uniform duration half-width (s)", durationJitter);
    cmd.AddValue("randomStartMin", "Earliest random-single blockage onset (s)", randomStartMin);
    cmd.AddValue("randomStartMax", "Latest random-single blockage onset (s)", randomStartMax);
    cmd.Parse(argc, argv);

    if (numFlows == 0)
    {
        std::cerr << "numFlows must be positive\n";
        return 1;
    }

    EnsureParentDir(outputFile);

    g_rxBytes.assign(numFlows, 0);
    g_peakQueueDelay = 0.0;
    g_linkCapBps = nomBps;
    g_carryingCapBps = nomBps;
    g_blocked = false;
    g_pLos = 1.0;
    g_predictorActive = false;
    g_lgccShareDivisor = shareLgccCap ? static_cast<double>(numFlows) : 1.0;
    g_predictor = nullptr;
    g_predictorChannel = nullptr;
    TcpLgcc::SetGlobalCarryingCapacity(0.0);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(segSize));
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(64 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(64 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocketBase::UseEcn", StringValue("On"));

    if (UsesLgcc(mode))
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TcpLgcc::GetTypeId()));
        Config::SetDefault("ns3::TcpLgcc::LinkRateBps",
                           DoubleValue(nomBps / g_lgccShareDivisor));
        Config::SetDefault("ns3::TcpLgcc::UsePacing", BooleanValue(true));
        Config::SetDefault("ns3::TcpLgcc::GammaInit", DoubleValue(0.30));
        Config::SetDefault("ns3::TcpLgcc::GammaConv", DoubleValue(0.05));
        Config::SetDefault("ns3::TcpLgcc::AlphaEwma", DoubleValue(0.05));
        SetLgccCarryingCap(nomBps);
        g_carryingCapBps = nomBps;
    }
    else if (mode == "bbr")
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TypeId::LookupByName("ns3::TcpBbr")));
    }
    else if (mode == "cubic")
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TypeId::LookupByName("ns3::TcpCubic")));
    }
    else
    {
        std::cerr << "Unknown mode: " << mode << "\n";
        return 1;
    }

    NodeContainer nodes;
    nodes.Create(3);

    InternetStackHelper internet;
    internet.Install(nodes);

    PointToPointHelper p2pAccess;
    p2pAccess.SetDeviceAttribute("DataRate", StringValue("10Gbps"));
    p2pAccess.SetChannelAttribute("Delay", StringValue("0.5ms"));
    NetDeviceContainer accessDevs = p2pAccess.Install(nodes.Get(0), nodes.Get(1));

    Ipv4AddressHelper addr;
    addr.SetBase("10.1.1.0", "255.255.255.0");
    addr.Assign(accessDevs);

    PointToPointHelper p2pBtl;
    p2pBtl.SetDeviceAttribute("DataRate",
                              DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    p2pBtl.SetChannelAttribute("Delay", StringValue("0.5ms"));
    NetDeviceContainer btlDevs = p2pBtl.Install(nodes.Get(1), nodes.Get(2));

    addr.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer btlIfaces = addr.Assign(btlDevs);

    g_bottleneckDev0 = DynamicCast<PointToPointNetDevice>(btlDevs.Get(0));
    g_bottleneckDev1 = DynamicCast<PointToPointNetDevice>(btlDevs.Get(1));

    uint32_t redMinPkts = 15;
    uint32_t redMaxPkts = 52;

    TrafficControlHelper tchUninstall;
    tchUninstall.Uninstall(btlDevs);

    TrafficControlHelper tchBtl;
    tchBtl.SetRootQueueDisc("ns3::RedQueueDisc",
                            "MinTh", DoubleValue(redMinPkts * segSize),
                            "MaxTh", DoubleValue(redMaxPkts * segSize),
                            "MaxSize", QueueSizeValue(QueueSize("500p")),
                            "LinkBandwidth",
                            DataRateValue(DataRate(static_cast<uint64_t>(nomBps))),
                            "LinkDelay", TimeValue(MilliSeconds(1)),
                            "UseEcn", BooleanValue(true),
                            "UseHardDrop", BooleanValue(false),
                            "QW", DoubleValue(1.0),
                            "LInterm", DoubleValue(1.0));

    QueueDiscContainer qdiscs = tchBtl.Install(btlDevs);
    qdiscs.Get(0)->TraceConnectWithoutContext("BytesInQueue",
                                              MakeCallback(&QueueBytesTrace));

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    for (uint32_t f = 0; f < numFlows; f++)
    {
        uint16_t port = static_cast<uint16_t>(5000 + f);
        Address sinkAddr(InetSocketAddress(btlIfaces.GetAddress(1), port));

        PacketSinkHelper sinkHelper("ns3::TcpSocketFactory", sinkAddr);
        ApplicationContainer sinkApps = sinkHelper.Install(nodes.Get(2));
        sinkApps.Start(Seconds(0.0));
        sinkApps.Stop(Seconds(simTime));
        sinkApps.Get(0)->TraceConnectWithoutContext("Rx",
            MakeBoundCallback(&SinkRxTrace, f));

        BulkSendHelper sender("ns3::TcpSocketFactory", sinkAddr);
        sender.SetAttribute("MaxBytes", UintegerValue(0));
        sender.SetAttribute("SendSize", UintegerValue(segSize));
        ApplicationContainer senderApps = sender.Install(nodes.Get(0));
        senderApps.Start(Seconds(0.01 + stagger * f));
        senderApps.Stop(Seconds(simTime));
    }

    std::vector<BlockageEvent> events;
    if (scenario == "deterministic")
    {
        events = MakeDeterministicSchedule(simTime);
    }
    else if (scenario == "stochastic")
    {
        events = MakeStochasticSchedule(seed, simTime, lambda, warmup,
                                        durationMean, durationJitter);
    }
    else if (scenario == "random-single")
    {
        events = MakeRandomSingleSchedule(seed, randomStartMin, randomStartMax,
                                          durationMean, durationJitter, simTime);
    }
    else
    {
        std::cerr << "Unknown scenario: " << scenario << "\n";
        return 1;
    }

    for (const auto& ev : events)
    {
        double t0 = ev.start;
        double t1 = ev.start + ev.duration;

        Simulator::Schedule(Seconds(t0), &SetBottleneckRate, blkBps, true, mode);
        Simulator::Schedule(Seconds(t1), &SetBottleneckRate, nomBps, false, mode);

        double lead = PredictiveLead(mode, tau, sensingLead, learnedLead);
        if (lead > 0.0)
        {
            double tPred = std::max(0.02, t0 - lead);
            double tPredRestore = std::max(tPred + 0.001, t1 - lead);
            Simulator::Schedule(Seconds(tPred), &InjectCarryingCap, blkBps);
            Simulator::Schedule(Seconds(tPredRestore), &InjectCarryingCap, nomBps);
        }
    }

    if (UsesObservationPredictor(mode))
    {
        g_predictor = CreateObject<BlockagePredictor>();
        const bool useHeuristic = (mode == "sensing");
        g_predictor->Initialize(useHeuristic, seed + 200);
        if (mode == "learned" && !g_predictor->LoadWeights(gruWeights))
        {
            std::cerr << "Could not load GRU weights from " << gruWeights << "\n";
            return 1;
        }
        g_predictorChannel = CreatePredictorObservationChannel(events, durationMean, seed + 300);
        Simulator::Schedule(Seconds(0.0),
                            &PredictorUpdate,
                            predictorDt,
                            simTime,
                            predictorThreshold,
                            predictorHysteresis,
                            blkBps,
                            nomBps);
    }

    std::ofstream ofs(outputFile);
    ofs << "time,aggregate_rate,link_capacity,queue_delay,carrying_capacity,"
        << "fairness,blockage,p_los,predictor_active";
    for (uint32_t f = 0; f < numFlows; f++)
    {
        ofs << ",flow" << f << "_rate";
    }
    ofs << "\n";
    Simulator::Schedule(Seconds(logStep), &LogInterval, &ofs, logStep);

    Simulator::Stop(Seconds(simTime + 0.1));
    std::cout << "ToN packet eval mode=" << mode
              << " scenario=" << scenario
              << " flows=" << numFlows
              << " seed=" << seed
              << " events=" << events.size()
              << " output=" << outputFile << "\n";
    Simulator::Run();
    Simulator::Destroy();
    ofs.close();

    std::cout << "Done. Wrote " << outputFile << "\n";
    return 0;
}
