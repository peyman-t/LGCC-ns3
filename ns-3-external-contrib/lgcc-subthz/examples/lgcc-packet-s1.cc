// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * lgcc-packet-s1.cc
 *
 * Packet-level corroboration of fluid-model Scenario S1.
 * Single greedy flow, one bottleneck link, three deterministic 10-ms
 * blockage events.  Compares LGCC-P, LGCC-R, TcpCubic, and TcpBbr.
 *
 * Topology:
 *   Sender[0] ──[10 Gbps, 0.5 ms]──> Middle[1] ──[1 Gbps*, 0.5 ms, RED/ECN]──> Receiver[2]
 *
 * (*) Bottleneck capacity drops to 100 Mbps during 10-ms blockage events.
 *
 * Blockage events (fixed schedule):
 *   t = 2.0 s, 4.0 s, 6.0 s  each lasting 10 ms
 *
 * Carrying-capacity injection for LGCC variants:
 *   LGCC-P: signal sent 1 ms BEFORE each event onset / recovery
 *   LGCC-R: signal sent AT event onset / recovery (reactive baseline)
 *   TcpCubic / TcpBbr: no injection (react via ECN/loss/RTT)
 *
 * Output CSV columns (same schema as fluid model):
 *   time, send_rate, link_capacity, queue_delay, carrying_capacity
 *
 * Build:
 *   ./ns3 build lgcc-packet-s1
 *
 * Run examples:
 *   ./ns3 run "lgcc-packet-s1 --mode=lgcc-p  --output=results/packet_level/LGCC-P_pkt_S1.csv"
 *   ./ns3 run "lgcc-packet-s1 --mode=lgcc-r  --output=results/packet_level/LGCC-R_pkt_S1.csv"
 *   ./ns3 run "lgcc-packet-s1 --mode=cubic   --output=results/packet_level/CUBIC_pkt_S1.csv"
 *   ./ns3 run "lgcc-packet-s1 --mode=bbr     --output=results/packet_level/BBR_pkt_S1.csv"
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"
#include "ns3/tcp-lgcc.h"

#include <fstream>
#include <string>
#include <vector>
#include <cmath>
#include <sys/stat.h>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("LgccPacketS1");

// ============================================================
//  Global measurement state
// ============================================================

static uint64_t  g_rxBytes        = 0;      // bytes received since last interval
static double    g_peakQueueDelay = 0;      // peak queue delay (s) in current interval
static double    g_linkCapBps     = 1.0e9;  // current bottleneck link capacity
static double    g_carryingCapBps = 1.0e9;  // current LGCC carrying capacity

// Traced callback: bytes received at sink
static void
SinkRxTrace(Ptr<const Packet> pkt, const Address& /*addr*/)
{
    g_rxBytes += pkt->GetSize();
}

// Traced callback: queue occupancy update — compute delay with CURRENT link rate
static void
QueueBytesTrace(uint32_t /*oldVal*/, uint32_t newVal)
{
    if (g_linkCapBps > 0)
    {
        double qd = (static_cast<double>(newVal) * 8.0) / g_linkCapBps;
        if (qd > g_peakQueueDelay) g_peakQueueDelay = qd;
    }
}

// ============================================================
//  Blockage management
// ============================================================

static Ptr<PointToPointNetDevice> g_bottleneckDev0;
static Ptr<PointToPointNetDevice> g_bottleneckDev1;

static void
SetBottleneckRate(double rateBps, const std::string& mode)
{
    g_linkCapBps = rateBps;
    DataRate dr(static_cast<uint64_t>(rateBps));
    if (g_bottleneckDev0) g_bottleneckDev0->SetDataRate(dr);
    if (g_bottleneckDev1) g_bottleneckDev1->SetDataRate(dr);

    // Update carrying capacity for reactive LGCC (exact simultaneous signal)
    if (mode == "lgcc-r")
    {
        TcpLgcc::SetGlobalCarryingCapacity(rateBps);
        g_carryingCapBps = rateBps;
    }
}

// Carrying-capacity injection for LGCC-P (predictive: τ = 1 ms early)
static void
InjectCarryingCap(double capBps)
{
    TcpLgcc::SetGlobalCarryingCapacity(capBps);
    g_carryingCapBps = capBps;
}

// ============================================================
//  Periodic CSV logging (every logInterval seconds)
// ============================================================

static void
LogInterval(std::ofstream* ofs, double logInterval)
{
    double t    = Simulator::Now().GetSeconds();
    double tput = (g_rxBytes * 8.0) / logInterval;  // bps in this interval

    *ofs << t << ","
         << tput << ","
         << g_linkCapBps << ","
         << g_peakQueueDelay << ","
         << g_carryingCapBps << "\n";

    g_rxBytes        = 0;
    g_peakQueueDelay = 0;   // reset peak for next interval
    Simulator::Schedule(Seconds(logInterval), &LogInterval, ofs, logInterval);
}

// ============================================================
//  Main
// ============================================================

int
main(int argc, char* argv[])
{
    // ---- defaults ----
    std::string mode       = "lgcc-p";
    std::string outputFile = "results/packet_level/pkt_S1.csv";
    double      simTime    = 8.5;
    uint32_t    segSize    = 1448;
    double      nomBps     = 1.0e9;   // 1 Gbps nominal
    double      blkBps     = 1.0e8;   // 100 Mbps during blockage (10:1 ratio as fluid S1)
    double      logStep    = 0.001;   // 1-ms logging interval (sub-blockage resolution)
    double      tau        = 0.005;   // LGCC-P prediction horizon (5 ms = 5×RTT)

    // Blockage events: onset times (s) and duration (s)
    const std::vector<double> blkOnset    = {2.0, 4.0, 6.0};
    const double              blkDuration = 0.010; // 10 ms

    CommandLine cmd;
    cmd.AddValue("mode",    "CC mode: lgcc-p, lgcc-r, cubic, bbr", mode);
    cmd.AddValue("output",  "Output CSV path",                       outputFile);
    cmd.AddValue("simTime", "Total simulation time (s)",             simTime);
    cmd.AddValue("tau",     "LGCC-P prediction horizon (s)",         tau);
    cmd.Parse(argc, argv);

    // ---- make output directory ----
    {
        std::string dir = outputFile.substr(0, outputFile.rfind('/'));
        if (!dir.empty()) ::mkdir(dir.c_str(), 0755);
    }

    // ---- TCP configuration ----
    Config::SetDefault("ns3::TcpSocket::SegmentSize",   UintegerValue(segSize));
    Config::SetDefault("ns3::TcpSocket::SndBufSize",    UintegerValue(64 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize",    UintegerValue(64 * 1024 * 1024));
    // ECN on by default for all CCs (needed for RED marking)
    Config::SetDefault("ns3::TcpSocketBase::UseEcn",    StringValue("On"));

    if (mode == "lgcc-p" || mode == "lgcc-r")
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TcpLgcc::GetTypeId()));
        Config::SetDefault("ns3::TcpLgcc::LinkRateBps",  DoubleValue(nomBps));
        Config::SetDefault("ns3::TcpLgcc::UsePacing",    BooleanValue(true));
        Config::SetDefault("ns3::TcpLgcc::GammaInit",    DoubleValue(0.30));
        Config::SetDefault("ns3::TcpLgcc::GammaConv",    DoubleValue(0.05));
        Config::SetDefault("ns3::TcpLgcc::AlphaEwma",    DoubleValue(0.05));
        // Initialise carrying cap to nominal
        TcpLgcc::SetGlobalCarryingCapacity(nomBps);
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

    // ---- Nodes ----
    NodeContainer nodes;
    nodes.Create(3); // 0=Sender, 1=Middle, 2=Receiver

    InternetStackHelper internet;
    internet.Install(nodes);

    // ---- Access link: Sender → Middle (10 Gbps, 0.5 ms, not the bottleneck) ----
    PointToPointHelper p2pAccess;
    p2pAccess.SetDeviceAttribute("DataRate",  StringValue("10Gbps"));
    p2pAccess.SetChannelAttribute("Delay",    StringValue("0.5ms"));
    NetDeviceContainer accessDevs = p2pAccess.Install(nodes.Get(0), nodes.Get(1));

    Ipv4AddressHelper addr;
    addr.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer accessIfaces = addr.Assign(accessDevs);

    // ---- Bottleneck link: Middle → Receiver (1 Gbps, 0.5 ms) ----
    PointToPointHelper p2pBtl;
    p2pBtl.SetDeviceAttribute("DataRate",  DataRateValue(DataRate(static_cast<uint64_t>(nomBps))));
    p2pBtl.SetChannelAttribute("Delay",    StringValue("0.5ms"));
    NetDeviceContainer btlDevs = p2pBtl.Install(nodes.Get(1), nodes.Get(2));

    addr.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer btlIfaces = addr.Assign(btlDevs);

    // Store pointers for runtime capacity updates
    g_bottleneckDev0 = DynamicCast<PointToPointNetDevice>(btlDevs.Get(0));
    g_bottleneckDev1 = DynamicCast<PointToPointNetDevice>(btlDevs.Get(1));

    // ---- RED queue on bottleneck (Middle side) ----
    // Match fluid-model parameters: maxth ≈ 75 kB
    uint32_t redMinPkts = 15;
    uint32_t redMaxPkts = 52;  // 52 × 1448 ≈ 75 kB

    TrafficControlHelper tchBtl;
    tchBtl.SetRootQueueDisc("ns3::RedQueueDisc",
        "MinTh",         DoubleValue(redMinPkts * segSize),
        "MaxTh",         DoubleValue(redMaxPkts * segSize),
        "MaxSize",       QueueSizeValue(QueueSize("500p")),
        "LinkBandwidth", DataRateValue(DataRate(static_cast<uint64_t>(nomBps))),
        "LinkDelay",     TimeValue(MilliSeconds(1)),
        "UseEcn",        BooleanValue(true),
        "UseHardDrop",   BooleanValue(false),
        "QW",            DoubleValue(1.0),   // instantaneous queue (LGCC convention)
        "LInterm",       DoubleValue(1.0));  // max marking probability = 1.0

    // Uninstall default qdisc before installing RED
    TrafficControlHelper tchUninstall;
    tchUninstall.Uninstall(btlDevs);

    QueueDiscContainer qdiscs = tchBtl.Install(btlDevs);
    // Trace queue occupancy on Middle's outgoing qdisc (index 0 = btlDevs.Get(0) side)
    qdiscs.Get(0)->TraceConnectWithoutContext("BytesInQueue",
        MakeCallback(&QueueBytesTrace));

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // ---- Applications ----
    uint16_t port = 5000;
    Address  sinkAddr(InetSocketAddress(btlIfaces.GetAddress(1), port));

    PacketSinkHelper sinkHelper("ns3::TcpSocketFactory", sinkAddr);
    ApplicationContainer sinkApps = sinkHelper.Install(nodes.Get(2));
    sinkApps.Start(Seconds(0.0));
    sinkApps.Stop(Seconds(simTime));
    sinkApps.Get(0)->TraceConnectWithoutContext("Rx", MakeCallback(&SinkRxTrace));

    BulkSendHelper sender("ns3::TcpSocketFactory", sinkAddr);
    sender.SetAttribute("MaxBytes", UintegerValue(0));
    sender.SetAttribute("SendSize", UintegerValue(segSize));
    ApplicationContainer senderApps = sender.Install(nodes.Get(0));
    senderApps.Start(Seconds(0.01));
    senderApps.Stop(Seconds(simTime));

    // ---- Schedule blockage events ----
    for (double t0 : blkOnset)
    {
        double tRestore = t0 + blkDuration;

        // Blockage onset: drop link capacity
        Simulator::Schedule(Seconds(t0),
            &SetBottleneckRate, blkBps, mode);

        // Blockage recovery: restore link capacity
        Simulator::Schedule(Seconds(tRestore),
            &SetBottleneckRate, nomBps, mode);

        // LGCC-P: inject carrying capacity τ seconds early
        if (mode == "lgcc-p")
        {
            double tPred = std::max(0.02, t0 - tau);
            Simulator::Schedule(Seconds(tPred),
                &InjectCarryingCap, blkBps);

            double tPredRestore = std::max(tPred + 0.001, tRestore - tau);
            Simulator::Schedule(Seconds(tPredRestore),
                &InjectCarryingCap, nomBps);
        }
    }

    // ---- CSV logging ----
    std::ofstream ofs(outputFile);
    ofs << "time,send_rate,link_capacity,queue_delay,carrying_capacity\n";
    Simulator::Schedule(Seconds(logStep), &LogInterval, &ofs, logStep);

    // ---- Run ----
    Simulator::Stop(Seconds(simTime + 0.1));
    std::cout << "Packet-level S1  mode=" << mode
              << "  output=" << outputFile << "\n";
    Simulator::Run();
    Simulator::Destroy();

    ofs.close();
    std::cout << "Done. Wrote " << outputFile << "\n";
    return 0;
}
