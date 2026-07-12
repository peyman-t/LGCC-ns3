// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * LGCC Packet-Level Example
 *
 * Chain topology: Sender → Relay1 → Relay2 → Receiver
 *
 * Uses:
 *   - TcpLgcc congestion control
 *   - LgccRelayApp at each intermediate node
 *   - RedQueueDisc with ECN marking
 *   - PointToPoint links
 *
 * Collects throughput and delay statistics.
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

// Our module headers
#include "ns3/lgcc-relay-app.h"
#include "ns3/sub-thz-channel.h"
#include "ns3/tcp-lgcc.h"

#include "ns3/point-to-point-net-device.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("LgccPacketLevel");

// ============================================================
//  Throughput trace
// ============================================================

static uint64_t g_totalRx = 0;
static uint64_t g_rxPkts = 0;
static Time g_lastTime = Seconds(0);

void
RxCallback(Ptr<const Packet> packet, const Address& address)
{
    g_totalRx += packet->GetSize();
    g_rxPkts++;
}

void
PrintThroughput()
{
    Time now = Simulator::Now();
    double elapsed = (now - g_lastTime).GetSeconds();
    if (elapsed > 0)
    {
        double tputGbps = (g_totalRx * 8.0) / elapsed / 1e9;
        std::cout << "t=" << now.GetSeconds() << "s  Throughput=" << tputGbps << " Gbps"
                  << "  RxBytes=" << g_totalRx << "  RxPkts=" << g_rxPkts << std::endl;
    }
    g_totalRx = 0;
    g_lastTime = now;
    Simulator::Schedule(Seconds(0.1), &PrintThroughput);
}

// ============================================================
//  Dynamic 6G Link Capacity Update
// ============================================================

void
UpdateLinkCapacity(Ptr<SubThzChannel> channel, NetDeviceContainer devs, Time interval,
                   std::string ccAlgo, double scaleFactor)
{
    // Query current 6G capacity and normalise to the target rate range
    double capBps = channel->GetCurrentCapacityBps() * scaleFactor;

    // Clamp to minimum (e.g. 1 Kbps) to avoid 0 errors
    if (capBps < 1000)
    {
        capBps = 1000;
    }

    DataRate rate(static_cast<uint64_t>(capBps));

    // Update both ends of the bottleneck point-to-point link
    Ptr<PointToPointNetDevice> dev0 = DynamicCast<PointToPointNetDevice>(devs.Get(0));
    Ptr<PointToPointNetDevice> dev1 = DynamicCast<PointToPointNetDevice>(devs.Get(1));
    if (dev0)
    {
        dev0->SetDataRate(rate);
    }
    if (dev1)
    {
        dev1->SetDataRate(rate);
    }

    // Feed capacity into LGCC carrying capacity so rate control tracks the channel
    if (ccAlgo == "lgcc")
    {
        TcpLgcc::SetGlobalCarryingCapacity(capBps);
    }

    // Reschedule
    Simulator::Schedule(interval, &UpdateLinkCapacity, channel, devs, interval, ccAlgo,
                        scaleFactor);
}

// ============================================================
//  Main
// ============================================================

int
main(int argc, char* argv[])
{
    // --- Default parameters ---
    std::string linkRate = "10Gbps";
    std::string linkDelay = "5us";
    std::string bottleneckRate = "1Gbps";
    std::string maxRate = "1Gbps"; // Cap for fair CC comparison
    double simTime = 1.0;          // seconds
    uint32_t numFlows = 1;
    uint32_t numHops = 2; // Number of intermediate relay nodes
    uint32_t segmentSize = 1448;
    uint32_t redMinTh = 50;      // RED min threshold (packets)
    uint32_t redMaxTh = 150;     // RED max threshold (packets)
    std::string ccAlgo = "lgcc"; // Congestion control: lgcc, bbr, cubic

    // 6G Sub-THz parameters
    bool useSubThz = false;
    double freqGhz = 140.0;
    double blockageRate = 1.0; // lambda_B (events/s)

    // --- Command line ---
    CommandLine cmd;
    cmd.AddValue("linkRate", "Link data rate", linkRate);
    cmd.AddValue("linkDelay", "Link propagation delay", linkDelay);
    cmd.AddValue("bottleneckRate", "Bottleneck link rate", bottleneckRate);
    cmd.AddValue("simTime", "Simulation time (seconds)", simTime);
    cmd.AddValue("numFlows", "Number of TCP flows", numFlows);
    cmd.AddValue("numHops", "Number of relay nodes", numHops);
    cmd.AddValue("segmentSize", "TCP segment size", segmentSize);
    cmd.AddValue("redMinTh", "RED min threshold (packets)", redMinTh);
    cmd.AddValue("redMaxTh", "RED max threshold (packets)", redMaxTh);

    cmd.AddValue("cc", "Congestion control algorithm: lgcc, bbr, cubic", ccAlgo);
    cmd.AddValue("use6g", "Use 6G Sub-THz channel (dynamic capacity)", useSubThz);
    cmd.AddValue("freq", "6G carrier frequency (140 or 220 GHz)", freqGhz);
    cmd.AddValue("blockage", "Blockage arrival rate (events/s)", blockageRate);
    cmd.AddValue("maxRate", "Maximum bottleneck rate cap (e.g. 1Gbps)", maxRate);
    cmd.Parse(argc, argv);

    // --- 6G Channel setup (before TCP config so bottleneckRate is known) ---
    Ptr<SubThzChannel> subThzChannel;
    double scaleFactor = 1.0; // Ratio to normalise raw Sub-THz capacity → maxRate
    if (useSubThz)
    {
        subThzChannel = CreateObject<SubThzChannel>();
        auto params = (freqGhz > 200) ? SubThzChannelParams::Default220GHz()
                                      : SubThzChannelParams::Default140GHz();
        params.lambdaB = blockageRate;
        subThzChannel->Initialize(params, 42); // Seed

        // Compute scale factor so that LoS capacity maps to maxRate.
        // E.g. 220 GHz LoS ≈ 50 Gbps → scaleFactor = 1 Gbps / 50 Gbps = 0.02
        // During blockage (~20 Gbps raw) the scaled value becomes ~0.4 Gbps.
        double losCap = subThzChannel->GetLosCapacityBps();
        double maxRateBps = static_cast<double>(DataRate(maxRate).GetBitRate());
        scaleFactor = maxRateBps / losCap;

        // Set bottleneck to maxRate (= scaled LoS capacity)
        bottleneckRate = maxRate;

        std::cout << "6G Channel Enabled (" << freqGhz << " GHz)" << std::endl;
        std::cout << "Raw LoS Capacity: " << losCap / 1e9 << " Gbps" << std::endl;
        std::cout << "Scale Factor: " << scaleFactor
                  << "  →  Bottleneck cap: " << maxRate << std::endl;

        // Note: wired linkRate is NOT auto-adjusted; the user controls it directly.
        // When the wired link equals maxRate (e.g. both 1 Gbps), the 6G link
        // is the bottleneck during blockage (its scaled capacity dips below LoS).
    }

    // --- TCP configuration ---
    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(segmentSize));
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(128 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(128 * 1024 * 1024));

    // Select congestion control algorithm
    if (ccAlgo == "lgcc")
    {
        Config::SetDefault("ns3::TcpSocket::InitialCwnd", UintegerValue(1000));
        Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpLgcc::GetTypeId()));
        Config::SetDefault("ns3::TcpLgcc::LinkRateBps",
                           DoubleValue(DataRate(bottleneckRate).GetBitRate()));
        Config::SetDefault("ns3::TcpLgcc::UsePacing", BooleanValue(true));
    }
    else if (ccAlgo == "bbr")
    {
        Config::SetDefault("ns3::TcpSocket::InitialCwnd", UintegerValue(10));
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TypeId::LookupByName("ns3::TcpBbr")));
    }
    else if (ccAlgo == "cubic")
    {
        Config::SetDefault("ns3::TcpSocket::InitialCwnd", UintegerValue(10));
        Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                           TypeIdValue(TypeId::LookupByName("ns3::TcpCubic")));
    }
    else
    {
        std::cerr << "Unknown CC algorithm: " << ccAlgo << std::endl;
        return 1;
    }

    // --- Create nodes ---
    // Topology: sender(s) → relay1 → relay2 → ... → relayN → receiver
    uint32_t totalNodes = 2 + numHops; // sender + relays + receiver
    NodeContainer nodes;
    nodes.Create(totalNodes);

    // --- Install internet stack ---
    InternetStackHelper internet;
    internet.Install(nodes);

    // --- Create point-to-point links ---
    PointToPointHelper p2p;
    p2p.SetDeviceAttribute("DataRate", StringValue(linkRate));
    p2p.SetChannelAttribute("Delay", StringValue(linkDelay));

    // Containers for devices and interfaces
    std::vector<NetDeviceContainer> devices;
    std::vector<Ipv4InterfaceContainer> interfaces;

    Ipv4AddressHelper address;

    for (uint32_t i = 0; i < totalNodes - 1; i++)
    {
        // Bottleneck on last link (before receiver)
        if (i == totalNodes - 2)
        {
            p2p.SetDeviceAttribute("DataRate", StringValue(bottleneckRate));
        }

        NetDeviceContainer dev = p2p.Install(nodes.Get(i), nodes.Get(i + 1));
        devices.push_back(dev);

        std::ostringstream subnet;
        subnet << "10.1." << (i + 1) << ".0";
        address.SetBase(Ipv4Address(subnet.str().c_str()), "255.255.255.0");
        Ipv4InterfaceContainer iface = address.Assign(dev);
        interfaces.push_back(iface);

        // If this is the bottleneck link and 6G is enabled, start dynamic updates
        if (useSubThz && i == totalNodes - 2)
        {
            Simulator::Schedule(Seconds(0),
                                &UpdateLinkCapacity,
                                subThzChannel,
                                dev,
                                MilliSeconds(1),
                                ccAlgo,
                                scaleFactor);
        }
    }

    // --- Install RED queue discs with ECN ---
    // First uninstall default queue discs installed by InternetStackHelper
    TrafficControlHelper tchUninstall;
    for (uint32_t i = 0; i < devices.size(); i++)
    {
        tchUninstall.Uninstall(devices[i]);
    }

    // Now install RED with ECN
    TrafficControlHelper tch;
    tch.SetRootQueueDisc("ns3::RedQueueDisc",
                         "MinTh",
                         DoubleValue(redMinTh * segmentSize),
                         "MaxTh",
                         DoubleValue(redMaxTh * segmentSize),
                         "MaxSize",
                         QueueSizeValue(QueueSize("1000p")),
                         "LinkBandwidth",
                         DataRateValue(DataRate(linkRate)),
                         "LinkDelay",
                         TimeValue(Time(linkDelay)),
                         "UseEcn",
                         BooleanValue(true),
                         "UseHardDrop",
                         BooleanValue(false));

    for (uint32_t i = 0; i < devices.size(); i++)
    {
        tch.Install(devices[i]);
    }

    // --- Populate routing tables ---
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // --- Install applications ---
    uint16_t basePort = 9000;

    // Receiver node (last node)
    Ptr<Node> receiverNode = nodes.Get(totalNodes - 1);
    // Receiver address (available from interfaces.back().GetAddress(1))

    // Relay applications on intermediate nodes
    for (uint32_t i = 1; i <= numHops; i++)
    {
        Ptr<Node> relayNode = nodes.Get(i);

        // Determine downstream address
        Ipv4Address downAddr = interfaces[i].GetAddress(1); // Next node's address
        uint16_t downPort = (i < numHops) ? (basePort + i) : (basePort + numHops);

        Ptr<LgccRelayApp> relayApp = CreateObject<LgccRelayApp>();
        relayApp->SetAttribute("LocalPort", UintegerValue(basePort + i - 1));
        relayApp->SetAttribute("RemoteAddress",
                               AddressValue(InetSocketAddress(downAddr, downPort)));
        relayApp->SetAttribute("LinkRate", DataRateValue(DataRate(linkRate)));
        relayApp->SetAttribute("Beta", DoubleValue(0.1));
        relayApp->SetAttribute("Interval", TimeValue(MilliSeconds(1)));

        relayNode->AddApplication(relayApp);
        relayApp->SetStartTime(Seconds(0.0));
        relayApp->SetStopTime(Seconds(simTime));
    }

    // Receiver: PacketSink on the last relay's downstream port
    PacketSinkHelper sinkHelper("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), basePort + numHops));
    ApplicationContainer sinkApps = sinkHelper.Install(receiverNode);
    sinkApps.Start(Seconds(0.0));
    sinkApps.Stop(Seconds(simTime));

    // Connect trace for throughput
    sinkApps.Get(0)->TraceConnectWithoutContext("Rx", MakeCallback(&RxCallback));

    // Sender: BulkSend to first relay
    Ipv4Address firstRelayAddr = interfaces[0].GetAddress(1);

    for (uint32_t f = 0; f < numFlows; f++)
    {
        BulkSendHelper sender("ns3::TcpSocketFactory", InetSocketAddress(firstRelayAddr, basePort));
        sender.SetAttribute("MaxBytes", UintegerValue(0)); // Unlimited
        sender.SetAttribute("SendSize", UintegerValue(segmentSize));

        ApplicationContainer senderApps = sender.Install(nodes.Get(0));
        senderApps.Start(Seconds(0.01 * (f + 1))); // Stagger starts slightly
        senderApps.Stop(Seconds(simTime));
    }

    // --- Throughput monitoring ---
    Simulator::Schedule(Seconds(0.1), &PrintThroughput);

    // --- Flow Monitor ---
    FlowMonitorHelper flowHelper;
    Ptr<FlowMonitor> flowMonitor = flowHelper.InstallAll();

    // --- Run ---
    Simulator::Stop(Seconds(simTime + 0.1));

    std::cout << "=== LGCC Packet-Level Simulation ===" << std::endl;
    std::cout << "CC: " << ccAlgo << std::endl;
    std::cout << "Links: " << linkRate << " (bottleneck: " << bottleneckRate << ")" << std::endl;
    std::cout << "Delay: " << linkDelay << " per hop" << std::endl;
    std::cout << "Hops: " << numHops << ", Flows: " << numFlows << std::endl;
    std::cout << "SimTime: " << simTime << "s" << std::endl;
    std::cout << "===================================" << std::endl;

    Simulator::Run();

    // --- Print flow statistics ---
    flowMonitor->CheckForLostPackets();
    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier>(flowHelper.GetClassifier());
    FlowMonitor::FlowStatsContainer stats = flowMonitor->GetFlowStats();

    double totalThroughput = 0;
    for (auto& s : stats)
    {
        Ipv4FlowClassifier::FiveTuple t = classifier->FindFlow(s.first);
        double tput = s.second.rxBytes * 8.0 / simTime / 1e9;
        double delay = 0;
        if (s.second.rxPackets > 0)
        {
            delay = s.second.delaySum.GetMicroSeconds() / (double)s.second.rxPackets;
        }
        totalThroughput += tput;

        std::cout << "Flow " << s.first << " (" << t.sourceAddress << " → " << t.destinationAddress
                  << ")"
                  << "  Throughput=" << tput << " Gbps"
                  << "  AvgDelay=" << delay << " µs"
                  << "  TxPkts=" << s.second.txPackets << "  RxPkts=" << s.second.rxPackets
                  << "  Lost=" << s.second.lostPackets << std::endl;
    }
    std::cout << "Total throughput: " << totalThroughput << " Gbps" << std::endl;

    Simulator::Destroy();
    return 0;
}
