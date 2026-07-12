// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * sub-thz-net-device.cc
 *
 * Point-to-point NetDevice for sub-THz links.
 */

#include "sub-thz-net-device.h"

#include "ns3/boolean.h"
#include "ns3/error-model.h"
#include "ns3/llc-snap-header.h"
#include "ns3/log.h"
#include "ns3/pointer.h"
#include "ns3/simulator.h"
#include "ns3/trace-source-accessor.h"
#include "ns3/uinteger.h"
#include "ns3/drop-tail-queue.h"

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("SubThzNetDevice");
NS_OBJECT_ENSURE_REGISTERED (SubThzNetDevice);

TypeId
SubThzNetDevice::GetTypeId ()
{
    static TypeId tid =
        TypeId ("ns3::SubThzNetDevice")
            .SetParent<NetDevice> ()
            .SetGroupName ("LgccSubthz")
            .AddConstructor<SubThzNetDevice> ()
            .AddAttribute ("DataRate",
                           "The default data rate for point to point links",
                           DataRateValue (DataRate ("20Gbps")),
                           MakeDataRateAccessor (&SubThzNetDevice::m_dataRate),
                           MakeDataRateChecker ())
            .AddAttribute ("Mtu",
                           "The MAC-level Maximum Transmission Unit",
                           UintegerValue (1500),
                           MakeUintegerAccessor (&SubThzNetDevice::SetMtu,
                                                 &SubThzNetDevice::GetMtu),
                           MakeUintegerChecker<uint16_t> ());
    return tid;
}

SubThzNetDevice::SubThzNetDevice ()
    : m_ifIndex (0),
      m_mtu (1500),
      m_dataRate (DataRate ("20Gbps")),
      m_interframeGap (Seconds (0)),
      m_linkUp (false),
      m_txMachineState (READY)
{
    NS_LOG_FUNCTION (this);
    m_queue = CreateObject<DropTailQueue<Packet>> ();
}

SubThzNetDevice::~SubThzNetDevice ()
{
    NS_LOG_FUNCTION (this);
}

void
SubThzNetDevice::SetChannel (Ptr<SubThzChannel> channel)
{
    NS_LOG_FUNCTION (this << channel);
    m_channel = channel;
    m_channel->Attach (this);
    m_linkUp = true;
    m_linkChangeCallbacks ();
}

void
SubThzNetDevice::SetDataRate (DataRate bps)
{
    m_dataRate = bps;
}

void
SubThzNetDevice::SetInterframeGap (Time t)
{
    m_interframeGap = t;
}

Ptr<SubThzChannel>
SubThzNetDevice::GetSubThzChannel () const
{
    return m_channel;
}

// ----- NetDevice Interface -----

void SubThzNetDevice::SetIfIndex (const uint32_t index) { m_ifIndex = index; }
uint32_t SubThzNetDevice::GetIfIndex () const { return m_ifIndex; }

Ptr<Channel>
SubThzNetDevice::GetChannel () const
{
    return m_channel;
}

void SubThzNetDevice::SetAddress (Address address)
{
    m_address = Mac48Address::ConvertFrom (address);
}

Address SubThzNetDevice::GetAddress () const { return m_address; }

bool SubThzNetDevice::SetMtu (const uint16_t mtu) { m_mtu = mtu; return true; }
uint16_t SubThzNetDevice::GetMtu () const { return m_mtu; }

bool SubThzNetDevice::IsLinkUp () const { return m_linkUp; }

void SubThzNetDevice::AddLinkChangeCallback (Callback<void> callback)
{
    m_linkChangeCallbacks.ConnectWithoutContext (callback);
}

bool SubThzNetDevice::IsBroadcast () const { return false; }
Address SubThzNetDevice::GetBroadcast () const { return Mac48Address ("ff:ff:ff:ff:ff:ff"); }
bool SubThzNetDevice::IsMulticast () const { return false; }
Address SubThzNetDevice::GetMulticast (Ipv4Address) const { return Mac48Address::GetMulticast (Ipv4Address ()); }
Address SubThzNetDevice::GetMulticast (Ipv6Address addr) const { return Mac48Address::GetMulticast (addr); }
bool SubThzNetDevice::IsBridge () const { return false; }
bool SubThzNetDevice::IsPointToPoint () const { return true; }

bool
SubThzNetDevice::Send (Ptr<Packet> packet, const Address& dest, uint16_t protocolNumber)
{
    NS_LOG_FUNCTION (this << packet << dest << protocolNumber);

    if (m_txMachineState == BUSY)
    {
        // Queue the packet
        m_queue->Enqueue (packet);
        return true;
    }

    m_txMachineState = BUSY;
    m_currentPkt = packet;

    // Compute transmission time based on current channel capacity
    double capacityBps = m_channel ? m_channel->GetCurrentCapacityBps () : m_dataRate.GetBitRate ();
    if (capacityBps <= 0) capacityBps = 1.0; // avoid division by zero

    Time txTime = Seconds ((double)(packet->GetSize () * 8) / capacityBps);
    Time propDelay = m_channel ? m_channel->GetDelay () : Seconds (0);

    // Find peer device
    Ptr<SubThzNetDevice> peer = nullptr;
    if (m_channel)
    {
        for (std::size_t i = 0; i < m_channel->GetNDevices (); i++)
        {
            Ptr<NetDevice> dev = m_channel->GetDevice (i);
            if (dev != this)
            {
                peer = DynamicCast<SubThzNetDevice> (dev);
                break;
            }
        }
    }

    if (peer)
    {
        Simulator::Schedule (txTime + propDelay,
                             &SubThzNetDevice::Receive, peer,
                             packet->Copy (), protocolNumber,
                             m_address, Mac48Address::ConvertFrom (dest));
    }

    Simulator::Schedule (txTime + m_interframeGap,
                         &SubThzNetDevice::TransmitComplete, this);

    return true;
}

bool
SubThzNetDevice::SendFrom (Ptr<Packet> packet, const Address& source, const Address& dest,
                           uint16_t protocolNumber)
{
    return Send (packet, dest, protocolNumber);
}

void
SubThzNetDevice::TransmitComplete ()
{
    m_txMachineState = READY;
    m_currentPkt = nullptr;

    // Send queued packet if available
    Ptr<Packet> p = m_queue->Dequeue ();
    if (p)
    {
        Send (p, GetBroadcast (), 0x0800);
    }
}

void
SubThzNetDevice::Receive (Ptr<Packet> packet, uint16_t protocolNumber,
                          Mac48Address from, Mac48Address to)
{
    NS_LOG_FUNCTION (this << packet);

    if (m_rxCallback.IsNull ())
    {
        return;
    }

    m_rxCallback (this, packet, protocolNumber, from);
}

Ptr<Node> SubThzNetDevice::GetNode () const { return m_node; }
void SubThzNetDevice::SetNode (Ptr<Node> node) { m_node = node; }
bool SubThzNetDevice::NeedsArp () const { return false; }

void SubThzNetDevice::SetReceiveCallback (NetDevice::ReceiveCallback cb)
{
    m_rxCallback = cb;
}

void SubThzNetDevice::SetPromiscReceiveCallback (PromiscReceiveCallback cb)
{
    m_promiscCallback = cb;
}

bool SubThzNetDevice::SupportsSendFrom () const { return true; }

} // namespace ns3
