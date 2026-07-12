// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-sender.cc
 *
 * LGCC Sender Application implementation for ns-3.
 */

#include "lgcc-sender.h"

#include "ns3/inet-socket-address.h"
#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/socket-factory.h"
#include "ns3/udp-socket-factory.h"
#include "ns3/uinteger.h"

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("LgccSenderApp");
NS_OBJECT_ENSURE_REGISTERED(LgccSenderApp);

// ============================================================
//  LgccFlowState Implementation
// ============================================================

void
LgccFlowState::Init(double capacityBps)
{
    xInit = capacityBps * 0.5;
    xMin = capacityBps * 0.001;
    x = xInit;
    pHat = 0.0;
    gammaInit = 0.30;
    gammaConv = 0.05;
    gamma = gammaInit;
    phi1 = 10.0;
    phi2 = 5.0;
    alphaEwma = 0.05;
    k = capacityBps;
    g1 = 0.05;
    g2 = 0.15;
    totalBytesSent = 0;
    totalBytesAcked = 0;
    ecnMarked = 0;
    totalAcks = 0;
}

void
LgccFlowState::UpdateRate(double ecnFraction, double carryingCapacity)
{
    // EWMA update of marking probability
    pHat = (1.0 - alphaEwma) * pHat + alphaEwma * ecnFraction;
    pHat = std::max(0.0, std::min(0.999, pHat));

    // Update carrying capacity
    k = std::max(carryingCapacity, xMin);

    // Dual estimate (target rate from marking probability)
    double logRatio = 0;
    if (pHat < 0.999)
    {
        logRatio = std::log(1.0 - pHat) * std::log(phi1) / std::log(phi2);
    }
    else
    {
        logRatio = -20.0;
    }
    double xHat = k * std::exp(logRatio);

    // Adaptive step size (Algorithm 1, lines 11-18)
    double diff = std::abs(x - xHat);
    double g1Abs = g1 * xHat;
    double g2Abs = g2 * xHat;

    if (diff <= g1Abs)
    {
        gamma = gammaConv;
    }
    else if (diff >= g2Abs)
    {
        gamma = gammaInit;
    }
    else
    {
        gamma = gammaConv + (gammaInit - gammaConv) * (diff - g1Abs) / (g2Abs - g1Abs);
    }

    // Primal-Dual rate update (Eq. 14)
    double logXOverK = (x > 0 && k > 0) ? std::log(x / k) / std::log(phi1) : 0.0;
    double log1MinusP = (pHat < 1.0) ? std::log(1.0 - pHat) / std::log(phi2) : -20.0;

    double xNew = x * gamma * (log1MinusP - logXOverK) + x;

    // Clamp to valid range
    x = std::max(xMin, std::min(xNew, k * 2.0));
}

void
LgccFlowState::UpdateRateDual(double ecnFraction, double carryingCapacity)
{
    pHat = (1.0 - alphaEwma) * pHat + alphaEwma * ecnFraction;
    pHat = std::max(0.0, std::min(0.999, pHat));
    k = std::max(carryingCapacity, xMin);

    double logRatio = std::log(1.0 - pHat) * std::log(phi1) / std::log(phi2);
    x = k * std::exp(logRatio);
    x = std::max(xMin, x);
}

// ============================================================
//  LgccSenderApp Implementation
// ============================================================

TypeId
LgccSenderApp::GetTypeId()
{
    static TypeId tid = TypeId("ns3::LgccSenderApp")
                            .SetParent<Application>()
                            .SetGroupName("LgccSubthz")
                            .AddConstructor<LgccSenderApp>()
                            .AddAttribute("PacketSize",
                                          "Size of packets in bytes",
                                          UintegerValue(1500),
                                          MakeUintegerAccessor(&LgccSenderApp::m_packetSize),
                                          MakeUintegerChecker<uint32_t>())
                            .AddAttribute("UpdateInterval",
                                          "Rate update interval",
                                          TimeValue(MicroSeconds(100)),
                                          MakeTimeAccessor(&LgccSenderApp::m_updateInterval),
                                          MakeTimeChecker())
                            .AddTraceSource("Rate",
                                            "Send rate trace",
                                            MakeTraceSourceAccessor(&LgccSenderApp::m_rateTrace),
                                            "ns3::LgccSenderApp::RateTracedCallback");
    return tid;
}

LgccSenderApp::LgccSenderApp()
    : m_algorithm(CcAlgorithm::LGCC_PREDICTIVE),
      m_tauMs(1.0),
      m_peerPort(9),
      m_flowId(0),
      m_numFlows(1),
      m_loopId(0),
      m_linkCapacityBps(0),
      m_downstreamRate(0),
      m_carryingCapacity(0),
      m_updateInterval(MicroSeconds(100)),
      m_running(false),
      m_packetSize(1500)
{
}

LgccSenderApp::~LgccSenderApp()
{
}

void
LgccSenderApp::SetCcAlgorithm(CcAlgorithm alg)
{
    m_algorithm = alg;
}

void
LgccSenderApp::SetPredictionHorizon(double tauMs)
{
    m_tauMs = tauMs;
}

void
LgccSenderApp::SetChannel(Ptr<SubThzChannel> channel)
{
    m_channel = channel;
}

void
LgccSenderApp::SetPredictor(Ptr<BlockagePredictor> predictor)
{
    m_predictor = predictor;
}

void
LgccSenderApp::SetQueue(Ptr<LgccRedQueue> queue)
{
    m_queue = queue;
}

void
LgccSenderApp::SetRemote(Address addr, uint16_t port)
{
    m_peerAddress = addr;
    m_peerPort = port;
}

void
LgccSenderApp::SetFlowId(uint32_t id)
{
    m_flowId = id;
}

void
LgccSenderApp::SetNumFlows(uint32_t n)
{
    m_numFlows = n;
}

void
LgccSenderApp::SetLoopId(uint32_t id)
{
    m_loopId = id;
}

double
LgccSenderApp::GetSendRate() const
{
    return m_flowState.x;
}

double
LgccSenderApp::GetCarryingCapacity() const
{
    return m_carryingCapacity;
}

double
LgccSenderApp::GetEcnProbability() const
{
    return m_flowState.pHat;
}

const LgccFlowState&
LgccSenderApp::GetFlowState() const
{
    return m_flowState;
}

void
LgccSenderApp::SetDownstreamRate(double rateBps)
{
    m_downstreamRate = rateBps;
}

void
LgccSenderApp::StartApplication()
{
    NS_LOG_FUNCTION(this);
    m_running = true;

    // Initialize flow state with link capacity
    m_linkCapacityBps = m_channel ? m_channel->GetLosCapacityBps() : 20e9;
    m_flowState.Init(m_linkCapacityBps);
    m_carryingCapacity = m_linkCapacityBps;

    // Create UDP socket
    if (!m_socket)
    {
        TypeId tid = TypeId::LookupByName("ns3::UdpSocketFactory");
        m_socket = Socket::CreateSocket(GetNode(), tid);
        if (InetSocketAddress::IsMatchingType(m_peerAddress))
        {
            m_socket->Bind();
            m_socket->Connect(
                InetSocketAddress(InetSocketAddress::ConvertFrom(m_peerAddress).GetIpv4(),
                                  m_peerPort));
        }
    }

    // Start periodic rate update
    m_updateEvent = Simulator::Schedule(m_updateInterval, &LgccSenderApp::PeriodicRateUpdate, this);

    // Start sending
    ScheduleSend();
}

void
LgccSenderApp::StopApplication()
{
    NS_LOG_FUNCTION(this);
    m_running = false;

    if (m_sendEvent.IsPending())
    {
        Simulator::Cancel(m_sendEvent);
    }
    if (m_updateEvent.IsPending())
    {
        Simulator::Cancel(m_updateEvent);
    }

    if (m_socket)
    {
        m_socket->Close();
    }
}

void
LgccSenderApp::ScheduleSend()
{
    if (!m_running)
    {
        return;
    }

    double rate = m_flowState.x;
    if (rate <= 0)
    {
        rate = m_flowState.xMin;
    }

    // Time to send one packet at current rate
    Time txInterval = Seconds((double)(m_packetSize * 8) / rate);

    // Clamp to reasonable bounds
    if (txInterval < MicroSeconds(1))
    {
        txInterval = MicroSeconds(1);
    }
    if (txInterval > MilliSeconds(100))
    {
        txInterval = MilliSeconds(100);
    }

    m_sendEvent = Simulator::Schedule(txInterval, &LgccSenderApp::SendPacket, this);
}

void
LgccSenderApp::SendPacket()
{
    if (!m_running || !m_socket)
    {
        return;
    }

    Ptr<Packet> packet = Create<Packet>(m_packetSize);
    m_socket->Send(packet);
    m_flowState.totalBytesSent += m_packetSize;

    ScheduleSend();
}

void
LgccSenderApp::UpdateCarryingCapacity()
{
    double linkCap = m_channel ? m_channel->GetCurrentCapacityBps() : m_linkCapacityBps;
    double nextRate = (m_downstreamRate > 0) ? m_downstreamRate : linkCap;

    switch (m_algorithm)
    {
    case CcAlgorithm::LGCC_PREDICTIVE: {
        if (m_channel && m_predictor)
        {
            // Feed beam state to predictor
            BeamState bs = m_channel->GetBeamState();
            m_predictor->AddObservation(bs);

            double pLos = m_predictor->Predict();

            // Conservative lower-confidence service forecast (Eq. 3)
            double predictedCap;
            if (pLos > 0.8)
            {
                predictedCap = linkCap; // High confidence LoS
            }
            else
            {
                predictedCap = pLos * linkCap; // Scale by P(LoS)
            }

            // Outage-safe floor k_min = 0.5 Gb/s (Paper Table II)
            constexpr double kMinBps = 0.5e9;
            // Capacity clipping k_max = nominal peak rate
            double kMax = m_linkCapacityBps;

            // Carrying capacity (Eq. 3): max{k_min, min{x̂_{i+1}, c̲_i, k_max}}
            predictedCap = std::max(kMinBps, std::min(predictedCap, kMax));

            // Outage hold-down mode (Algorithm 1, lines 5-9)
            constexpr double cOut = 1.0e9; // Outage threshold
            if (predictedCap <= cOut)
            {
                m_carryingCapacity = kMinBps;
            }
            else
            {
                m_carryingCapacity = std::min(nextRate, predictedCap);
            }
        }
        else
        {
            m_carryingCapacity = std::min(nextRate, linkCap);
        }
        break;
    }
    case CcAlgorithm::LGCC_REACTIVE: {
        m_carryingCapacity = std::min(nextRate, linkCap);
        break;
    }
    case CcAlgorithm::ORACLE: {
        if (m_channel)
        {
            // Perfect knowledge: peek at future channel state
            double futureCap = linkCap;
            if (m_channel->InPrecursorPhase())
            {
                double blockedSnr = m_channel->ComputeSnr(true);
                futureCap = m_channel->ComputeCapacity(blockedSnr);
            }
            constexpr double kMinBps = 0.5e9;
            double kMax = m_linkCapacityBps;
            futureCap = std::max(kMinBps, std::min(futureCap, kMax));
            m_carryingCapacity = std::min(nextRate, futureCap);
        }
        else
        {
            m_carryingCapacity = std::min(nextRate, linkCap);
        }
        break;
    }
    }
}

void
LgccSenderApp::PeriodicRateUpdate()
{
    if (!m_running)
    {
        return;
    }

    // Update carrying capacity
    UpdateCarryingCapacity();

    // Get ECN marking probability from queue
    double ecnFraction = m_queue ? m_queue->ComputeMarkingProbability() : 0.0;

    // Clamp carrying capacity to link capacity
    double linkCap = m_channel ? m_channel->GetCurrentCapacityBps() : m_linkCapacityBps;

    // Update LGCC rate control
    m_flowState.UpdateRate(ecnFraction, m_carryingCapacity);

    // Clamp send rate to link capacity
    m_flowState.x = std::min(m_flowState.x, linkCap);

    // Fire trace
    m_rateTrace(Simulator::Now().GetSeconds(), m_flowState.x, m_carryingCapacity);

    NS_LOG_DEBUG("LgccSender[" << m_loopId << ":" << m_flowId << "] rate=" << m_flowState.x / 1e9
                               << " Gbps"
                               << " K=" << m_carryingCapacity / 1e9 << " Gbps"
                               << " p=" << m_flowState.pHat);

    // Reschedule
    m_updateEvent = Simulator::Schedule(m_updateInterval, &LgccSenderApp::PeriodicRateUpdate, this);
}

} // namespace ns3
