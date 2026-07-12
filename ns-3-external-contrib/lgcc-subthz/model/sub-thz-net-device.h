// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * sub-thz-net-device.h
 *
 * Point-to-point NetDevice for sub-THz links in ns-3.
 * Wraps SubThzChannel to provide standard NetDevice interface.
 */

#ifndef SUB_THZ_NET_DEVICE_H
#define SUB_THZ_NET_DEVICE_H

#include "sub-thz-channel.h"

#include "ns3/address.h"
#include "ns3/callback.h"
#include "ns3/data-rate.h"
#include "ns3/mac48-address.h"
#include "ns3/net-device.h"
#include "ns3/node.h"
#include "ns3/nstime.h"
#include "ns3/packet.h"
#include "ns3/ptr.h"
#include "ns3/queue.h"
#include "ns3/traced-callback.h"

namespace ns3 {

class SubThzNetDevice : public NetDevice
{
  public:
    static TypeId GetTypeId ();

    SubThzNetDevice ();
    ~SubThzNetDevice () override;

    // Link to channel
    void SetChannel (Ptr<SubThzChannel> channel);
    void SetDataRate (DataRate bps);
    void SetInterframeGap (Time t);

    // Access to underlying channel model
    Ptr<SubThzChannel> GetSubThzChannel () const;

    // ----- NetDevice interface -----
    void SetIfIndex (const uint32_t index) override;
    uint32_t GetIfIndex () const override;
    Ptr<Channel> GetChannel () const override;
    void SetAddress (Address address) override;
    Address GetAddress () const override;
    bool SetMtu (const uint16_t mtu) override;
    uint16_t GetMtu () const override;
    bool IsLinkUp () const override;
    void AddLinkChangeCallback (Callback<void> callback) override;
    bool IsBroadcast () const override;
    Address GetBroadcast () const override;
    bool IsMulticast () const override;
    Address GetMulticast (Ipv4Address multicastGroup) const override;
    Address GetMulticast (Ipv6Address addr) const override;
    bool IsBridge () const override;
    bool IsPointToPoint () const override;
    bool Send (Ptr<Packet> packet, const Address& dest, uint16_t protocolNumber) override;
    bool SendFrom (Ptr<Packet> packet, const Address& source, const Address& dest,
                   uint16_t protocolNumber) override;
    Ptr<Node> GetNode () const override;
    void SetNode (Ptr<Node> node) override;
    bool NeedsArp () const override;
    void SetReceiveCallback (NetDevice::ReceiveCallback cb) override;
    void SetPromiscReceiveCallback (PromiscReceiveCallback cb) override;
    bool SupportsSendFrom () const override;

    // Receive from the channel (called by peer device)
    void Receive (Ptr<Packet> packet, uint16_t protocolNumber,
                  Mac48Address from, Mac48Address to);

  private:
    void TransmitComplete ();

    Ptr<SubThzChannel> m_channel;
    Ptr<Node> m_node;
    Mac48Address m_address;
    uint32_t m_ifIndex;
    uint16_t m_mtu;
    DataRate m_dataRate;
    Time m_interframeGap;
    bool m_linkUp;

    Ptr<Packet> m_currentPkt;
    NetDevice::ReceiveCallback m_rxCallback;
    NetDevice::PromiscReceiveCallback m_promiscCallback;
    TracedCallback<> m_linkChangeCallbacks;

    // Tx state machine
    enum TxMachineState { READY, BUSY };
    TxMachineState m_txMachineState;

    // Queue for pending packets
    Ptr<Queue<Packet>> m_queue;
};

} // namespace ns3

#endif // SUB_THZ_NET_DEVICE_H
