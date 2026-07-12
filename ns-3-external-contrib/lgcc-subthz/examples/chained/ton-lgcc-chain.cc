// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * ton-lgcc-chain: two-loop LGCC chain through a relay (proxy), packet level.
 *
 *   N senders --- 10G/0.5ms --- [relay] --- nomBps/0.5ms RED/ECN --- sink
 *
 * Loop 1: sender_i -> relay (terminated by LgccRelayApp; no shared queue).
 * Loop 2: relay -> sink, ONE LGCC connection per incoming flow; the flows
 *         compete at the bottleneck RED queue, reach the dual equilibrium,
 *         and each flow's LGCC rate is echoed upstream as the per-flow
 *         carrying capacity in the advertised receive window (k = rwnd*8).
 *
 * Config defaults follow the LGCC paper (results.tex): gammaInit 0.3,
 * gammaConv 0.05, phi1 10, phi2 5 (deflation), alpha 0.05, RED min/max
 * 15/52 pkts (~75 KB), wq 1, maxp 1, ECN marking.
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
#include <iomanip>
#include <random>
#include <sys/stat.h>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("TonLgccChain");

static std::vector<uint64_t> g_rxBytes;
static std::vector<uint64_t> g_rxBytesPrev;
static Ptr<QueueDisc> g_redQ;
static Ptr<LgccRelayApp> g_relay;
static Ptr<PointToPointNetDevice> g_bottleDev;
static double g_linkBps = 1e9;
static Ptr<BlockagePredictor> g_predictor;
static Ptr<SubThzChannel> g_predictorChannel;
static double g_pLos = 1.0;
static bool g_predictorActive = false;

// Physical bottleneck capacity change (the blockage itself).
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
        // RED uses LinkBandwidth for idle decay; LgccProxyQueueDisc has no
        // such attribute -- ignore quietly there.
        g_redQ->SetAttributeFailSafe("LinkBandwidth",
                                     DataRateValue(DataRate(static_cast<uint64_t>(bps))));
    }
}

// The relay's knowledge of its egress capacity.  Reactive: updated together
// with the PHY (OMNeT++ LGCC2 re-reads the egress PPP rate every ACK).
// Predictive: updated tau seconds EARLY (sensing/GRU lead) so the loops
// pre-drain before the capacity actually drops.
static void
SetRelayClamp(double bps)
{
    if (g_relay)
    {
        g_relay->SetDownLinkRate(bps);
    }
}

// Observation-driven predictor (sensing heuristic or trained GRU): samples
// the sub-THz beam state and drives the relay clamp from P(LoS), exactly as
// the predictor drives the carrying capacity in ton-lgcc-loop -- but here
// the signal travels in-band (clamp -> dual snap -> rwnd) instead of via
// the global static.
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

            // Debounce: act only on three consecutive agreeing samples
            // (0.3 ms at the 0.1 ms cadence, negligible against the ~6 ms
            // horizon).  Single-sample P(LoS) flaps after a restore would
            // otherwise trigger instant false drains whose recovery now
            // climbs the rate-limited feedback staircase.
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
                SetRelayClamp(blkBps);
                g_predictorActive = true;
            }
            // Asymmetric horizon: DRAIN on the prediction (the H-step
            // lookahead is the whole point at onset), but RELEASE only when
            // the link is observed clear right now -- the same lookahead at
            // release would re-open the loops ~H early and blast the still-
            // blocked link (seed-dependent restore bumps).
            else if (clearStreak >= 3 && g_predictorActive && obs.rsrpNorm > 0.55)
            {
                SetRelayClamp(nomBps);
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

struct BlockageEvent
{
    double start;
    double duration;
};

// Poisson blockage arrivals (same generator as ton-lgcc-loop).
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

static Ptr<SubThzChannel>
MakeObservationChannel(const std::vector<BlockageEvent>& events, uint64_t seed)
{
    auto params = SubThzChannelParams::Default140GHz();
    params.deterministicBlockage = true;
    params.blockageTimes.clear();
    double sum = 0.0;
    for (const auto& ev : events)
    {
        params.blockageTimes.push_back(ev.start);
        sum += ev.duration;
    }
    params.blockageDurationS =
        events.empty() ? 0.01 : sum / static_cast<double>(events.size());
    params.blockageRampS = 0.00025;
    params.blockedRateFraction = 0.1;

    Ptr<SubThzChannel> channel = CreateObject<SubThzChannel>();
    channel->Initialize(params, seed);
    return channel;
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

    double qDelay = 0;
    if (g_redQ)
    {
        qDelay = g_redQ->GetNBytes() * 8.0 / g_linkBps;
    }

    double sum = 0;
    double sumSq = 0;
    for (double r : rates)
    {
        sum += r;
        sumSq += r * r;
    }
    double fairness = (sumSq > 0) ? (sum * sum) / (rates.size() * sumSq) : 1.0;

    std::vector<LgccRelayApp::FlowDiag> fd;
    if (g_relay)
    {
        g_relay->GetFlowDiag(fd);
    }
    double backlog = 0;
    for (const auto& d : fd)
    {
        backlog += static_cast<double>(d.backlogBytes);
    }

    *ofs << now << "," << agg << "," << g_linkBps << "," << qDelay << "," << fairness << ","
         << backlog;
    for (double r : rates)
    {
        *ofs << "," << r;
    }
    for (size_t i = 0; i < g_rxBytes.size(); i++)
    {
        double k = (i < fd.size()) ? fd[i].advCapBps : 0.0;
        *ofs << "," << k;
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
    double phi1 = 10.0;
    double phi2 = 5.0;
    double alphaEwma = 0.2; // p_hat EWMA: 0.05 (paper) too laggy at 1 ms
                            // windows, 0 (code, latest window) too twitchy
                            // at N>1; 0.2 balances
    double gammaInit = 0.30;
    double gammaConv = 0.05;
    double backoff = 0.7;
    std::string lgccMethod = "PrimalDual";
    double dropThresh = 0.5;
    bool adaptiveGamma = true;
    bool appLimitedGuard = true;
    bool deterministicMarking = false;
    uint32_t redMinPkts = 1;   // ini EndToEnd-LGC band 1/100: the wide band
    uint32_t redMaxPkts = 100; // keeps the marking-loop gain stable at 1G/1ms
    double redQw = 0.05;     // RED qAvg weight: low-pass the queue so marking
                             // tracks the average, not per-ms jitter (QW=1 =
                             // instantaneous).  0.05 ~ 20-packet time
                             // constant: smooths steady-state marking but
                             // decays fast enough after a capacity drop that
                             // stale qAvg doesn't ghost-mark the blocked link
                             // (0.002 strangled blockage recovery).
    uint32_t bufPkts = 1666; // OMNeT++ ini frameCapacity: absorb marking-lag
                             // transients as ECN marks, never as drops
    std::string queueType = "proxy"; // proxy = OMNeT++ relay marking
                                     // (per-flow equilibrium probability,
                                     // stable by construction) | red
    double initCapBps = 10e6;
    double feedbackMs = 1.0;
    double blkStart = 0.0; // blockage start (s); 0 = no blockage
    double blkDur = 0.1;   // blockage duration (s)
    double blkBps = 1.0e8; // blocked bottleneck capacity (bps)
    double tau = 0.0;      // prediction lead (s); 0 = reactive
    std::string mode = "reactive"; // reactive | oracle (uses tau) | sensing | learned
    std::string gruWeights = "../ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt";
    double predictorDt = 0.0001;
    double predictorThreshold = 0.50; // sweep 2026-06-10: 0.50 never late, fewest false drains
    double predictorHysteresis = 0.05;
    uint64_t seed = 42;
    std::string scenario = "single"; // single (blkStart) | stochastic (Poisson)
    double lambda = 1.0;             // stochastic: blockage arrivals (events/s)
    double durationMean = 0.010;     // stochastic: mean blockage duration (s)
    double durationJitter = 0.005;   // stochastic: uniform half-width (s)
    double warmup = 1.0;             // stochastic: no blockage before this time
    std::string outputFile = "results/chain/chain.csv";
    std::string diagFile;

    CommandLine cmd;
    cmd.AddValue("numFlows", "Number of flows", numFlows);
    cmd.AddValue("simTime", "Simulation time (s)", simTime);
    cmd.AddValue("stagger", "Flow start stagger (s)", stagger);
    cmd.AddValue("nomBps", "Bottleneck capacity (bps)", nomBps);
    cmd.AddValue("phi1", "LGC base phi_1", phi1);
    cmd.AddValue("phi2", "Deflation base phi_2", phi2);
    cmd.AddValue("alpha", "p_hat EWMA alpha (paper: 0.05)", alphaEwma);
    cmd.AddValue("gammaInit", "Initial step size", gammaInit);
    cmd.AddValue("gammaConv", "Converged step size", gammaConv);
    cmd.AddValue("backoff", "Per-update backoff bound (0=off)", backoff);
    cmd.AddValue("method", "Primal | Dual1 | Dual2 | PrimalDual", lgccMethod);
    cmd.AddValue("dropThresh", "PrimalDual sudden-drop threshold", dropThresh);
    cmd.AddValue("adaptiveGamma", "OMNeT++ lgccAdaptiveR", adaptiveGamma);
    cmd.AddValue("appGuard", "Enable the app-limited growth guard", appLimitedGuard);
    cmd.AddValue("deterministicMarking",
                 "Diagnostic: periodic instead of Bernoulli terminal marks",
                 deterministicMarking);
    cmd.AddValue("redMinPkts", "RED min threshold (packets)", redMinPkts);
    cmd.AddValue("redMaxPkts", "RED max threshold (packets)", redMaxPkts);
    cmd.AddValue("qw", "RED qAvg weight QW (1 = instantaneous)", redQw);
    cmd.AddValue("queue", "Bottleneck AQM: proxy | red", queueType);
    cmd.AddValue("bufPkts", "Bottleneck buffer (packets)", bufPkts);
    cmd.AddValue("initCap", "Relay bootstrap carrying capacity (bps)", initCapBps);
    cmd.AddValue("feedbackMs", "Relay feedback period (ms)", feedbackMs);
    cmd.AddValue("output", "Output CSV", outputFile);
    cmd.AddValue("diag", "Per-RTT sender diagnostic CSV (empty = off)", diagFile);
    cmd.AddValue("blkStart", "Blockage start time (s); 0 = none", blkStart);
    cmd.AddValue("blkDur", "Blockage duration (s)", blkDur);
    cmd.AddValue("blkBps", "Blocked bottleneck capacity (bps)", blkBps);
    cmd.AddValue("tau", "Prediction lead (s); 0 = reactive", tau);
    cmd.AddValue("bDelay", "Bottleneck link delay (e.g. 0.5ms, 5ms)", bottleneckDelay);
    cmd.AddValue("mode", "reactive | oracle (tau) | sensing | learned", mode);
    cmd.AddValue("gruWeights", "Trained GRU weights (learned mode)", gruWeights);
    cmd.AddValue("predictorDt", "Predictor sampling interval (s)", predictorDt);
    cmd.AddValue("predictorThreshold", "Pre-drain threshold on P(LoS)", predictorThreshold);
    cmd.AddValue("predictorHysteresis", "Release hysteresis", predictorHysteresis);
    cmd.AddValue("seed", "Schedule/observation seed", seed);
    cmd.AddValue("scenario", "single | stochastic", scenario);
    cmd.AddValue("lambda", "Stochastic blockage rate (events/s)", lambda);
    cmd.AddValue("durationMean", "Stochastic mean blockage duration (s)", durationMean);
    cmd.AddValue("durationJitter", "Stochastic duration half-width (s)", durationJitter);
    cmd.AddValue("warmup", "No stochastic blockage before this time (s)", warmup);
    cmd.Parse(argc, argv);

    EnsureParentDir(outputFile);
    g_rxBytes.assign(numFlows, 0);
    g_rxBytesPrev.assign(numFlows, 0);
    g_linkBps = nomBps;

    // No out-of-band capacity: k travels in the receive-window field only.
    TcpLgccLoop::SetGlobalCarryingCapacity(0.0);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(segSize));
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(64 * 1024 * 1024));
    // Sink receive buffer must advertise more than link/8 bytes so the
    // last loop's carrying capacity resolves to 0.99 * link (OMNeT++ sets
    // advertisedWindow = 655350000 for the same reason).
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
    Config::SetDefault("ns3::TcpLgccLoop::AppLimitedGuard", BooleanValue(appLimitedGuard));
    Config::SetDefault("ns3::TcpLgccLoop::InitCwnd", UintegerValue(2));
    Config::SetDefault("ns3::TcpLgccLoop::UsePacing", BooleanValue(true));
    // All LGCC senders read k from the peer's advertised window (in-band).
    Config::SetDefault("ns3::TcpLgccLoop::UseRwndCap", BooleanValue(true));

    NodeContainer nodes;
    nodes.Create(3); // 0 = senders, 1 = relay, 2 = sink

    InternetStackHelper internet;
    internet.Install(nodes);

    PointToPointHelper p2pAccess;
    p2pAccess.SetDeviceAttribute("DataRate", StringValue(accessRate));
    p2pAccess.SetChannelAttribute("Delay", StringValue(accessDelay));
    NetDeviceContainer devAccess = p2pAccess.Install(nodes.Get(0), nodes.Get(1));

    PointToPointHelper p2pBottle;
    p2pBottle.SetDeviceAttribute("DataRate", DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    p2pBottle.SetChannelAttribute("Delay", StringValue(bottleneckDelay));
    NetDeviceContainer devBottle = p2pBottle.Install(nodes.Get(1), nodes.Get(2));

    // Bottleneck AQM at the relay egress.  Default: the OMNeT++ relay
    // marking (TCPRelayApp::getMarkingProb) -- each flow is marked at its
    // fixed equilibrium probability 1-(w/Sum w)^(ln phi2/ln phi1) plus a
    // queue-overload term.  No queue-coupled feedback loop, hence no
    // marking-induced oscillation.  "red" keeps the shared RED/ECN coupling
    // (paper Eq. dual2) for comparison.
    TrafficControlHelper tch;
    if (queueType == "proxy")
    {
        // Overload term sized for refill transients: with the snap-based
        // rate control a capacity-restore refills the pipes with a ~150-200
        // packet burst; a 15-packet threshold turned that into near-full
        // marking and a post-recovery rate dip (p_hat overshoot to ~0.93).
        tch.SetRootQueueDisc("ns3::LgccProxyQueueDisc",
                             "MaxSize",
                             QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, bufPkts)),
                             "Phi1", DoubleValue(phi1),
                             "Phi2", DoubleValue(phi2),
                             "DeterministicMarking", BooleanValue(deterministicMarking),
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

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    Ipv4Address relayIp = ifAccess.GetAddress(1);
    Ipv4Address sinkIp = ifBottle.GetAddress(1);

    const uint16_t relayPort = 7000;
    const uint16_t sinkBasePort = 9000;

    // Relay (the proxy) on node 1.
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

    // Senders on node 0 -> relay.
    for (uint32_t f = 0; f < numFlows; f++)
    {
        BulkSendHelper sender("ns3::TcpSocketFactory", InetSocketAddress(relayIp, relayPort));
        sender.SetAttribute("MaxBytes", UintegerValue(0));
        sender.SetAttribute("SendSize", UintegerValue(segSize));
        ApplicationContainer apps = sender.Install(nodes.Get(0));
        apps.Start(Seconds(0.01 + stagger * f));
        apps.Stop(Seconds(simTime));
    }

    // Optional per-RTT sender diagnostics (loop-1 and loop-2 senders).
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
            double qPkts = g_redQ ? g_redQ->GetNPackets() : 0;
            os << qPkts << ",0";
        });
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
        events = MakeStochasticSchedule(seed, simTime, lambda, warmup, durationMean,
                                        durationJitter);
    }
    else if (blkStart > 0.0)
    {
        events.push_back({blkStart, blkDur});
    }

    if (!events.empty())
    {
        for (const auto& ev : events)
        {
            Simulator::Schedule(Seconds(ev.start), &SetPhyRate, blkBps);
            Simulator::Schedule(Seconds(ev.start + ev.duration), &SetPhyRate, nomBps);
        }

        if (mode == "sensing" || mode == "learned")
        {
            // Observation-driven clamp: the predictor watches the beam and
            // decides drain and release for every event.
            g_predictor = CreateObject<BlockagePredictor>();
            g_predictor->Initialize(mode == "sensing", seed + 200);
            if (mode == "learned" && !g_predictor->LoadWeights(gruWeights))
            {
                std::cerr << "Could not load GRU weights from " << gruWeights << "\n";
                return 1;
            }
            g_predictorChannel = MakeObservationChannel(events, seed + 300);
            Simulator::Schedule(Seconds(0.0), &PredictorUpdate, predictorDt, simTime,
                                predictorThreshold, predictorHysteresis, blkBps, nomBps);
        }
        else
        {
            // Scheduled clamp.  The DROP leads the PHY by tau (oracle
            // pre-drain); the RESTORE goes with the PHY -- with the
            // capacity-rise dual snap the upward response is instant, so
            // pre-raising would only blast the still-blocked link.
            for (const auto& ev : events)
            {
                double tDown = std::max(0.02, ev.start - tau);
                Simulator::Schedule(Seconds(tDown), &SetRelayClamp, blkBps);
                Simulator::Schedule(Seconds(ev.start + ev.duration), &SetRelayClamp,
                                    nomBps);
            }
        }
    }
    std::cout << "events=" << events.size() << " mode=" << mode << "\n";

    std::cout << "ToN LGCC chain flows=" << numFlows << " bottleneck=" << nomBps / 1e6
              << "Mb/s method=" << lgccMethod << " phi=" << phi1 << "/" << phi2
              << " alpha=" << alphaEwma << " RED=" << redMinPkts << "/" << redMaxPkts
              << " output=" << outputFile << "\n";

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
