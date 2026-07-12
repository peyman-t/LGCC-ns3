// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-receiver.cc
 */

#include "lgcc-receiver.h"

#include "ns3/inet-socket-address.h"
#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/socket-factory.h"
#include "ns3/udp-socket-factory.h"
#include "ns3/uinteger.h"

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("LgccReceiverApp");
NS_OBJECT_ENSURE_REGISTERED (LgccReceiverApp);

TypeId
LgccReceiverApp::GetTypeId ()
{
    static TypeId tid =
        TypeId ("ns3::LgccReceiverApp")
            .SetParent<Application> ()
            .SetGroupName ("LgccSubthz")
            .AddConstructor<LgccReceiverApp> ()
            .AddAttribute ("Port",
                           "Listening port",
                           UintegerValue (9),
                           MakeUintegerAccessor (&LgccReceiverApp::m_port),
                           MakeUintegerChecker<uint16_t> ())
            .AddTraceSource ("Rx",
                             "Packet received",
                             MakeTraceSourceAccessor (&LgccReceiverApp::m_rxTrace),
                             "ns3::Packet::TracedCallback");
    return tid;
}

LgccReceiverApp::LgccReceiverApp ()
    : m_port (9),
      m_totalRx (0)
{
}

LgccReceiverApp::~LgccReceiverApp ()
{
}

void
LgccReceiverApp::SetPort (uint16_t port)
{
    m_port = port;
}

uint64_t
LgccReceiverApp::GetTotalRx () const
{
    return m_totalRx;
}

void
LgccReceiverApp::StartApplication ()
{
    if (!m_socket)
    {
        TypeId tid = TypeId::LookupByName ("ns3::UdpSocketFactory");
        m_socket = Socket::CreateSocket (GetNode (), tid);
        m_socket->Bind (InetSocketAddress (Ipv4Address::GetAny (), m_port));
    }
    m_socket->SetRecvCallback (MakeCallback (&LgccReceiverApp::HandleRead, this));
}

void
LgccReceiverApp::StopApplication ()
{
    if (m_socket)
    {
        m_socket->Close ();
        m_socket->SetRecvCallback (MakeNullCallback<void, Ptr<Socket>> ());
    }
}

void
LgccReceiverApp::HandleRead (Ptr<Socket> socket)
{
    Ptr<Packet> packet;
    Address from;
    while ((packet = socket->RecvFrom (from)))
    {
        m_totalRx += packet->GetSize ();
        m_rxTrace (packet, from);
    }
}

} // namespace ns3
