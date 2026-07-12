// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-receiver.h
 *
 * LGCC Receiver Application: sink that echoes carrying capacity back.
 */

#ifndef LGCC_RECEIVER_H
#define LGCC_RECEIVER_H

#include "ns3/application.h"
#include "ns3/event-id.h"
#include "ns3/socket.h"
#include "ns3/traced-callback.h"

namespace ns3 {

class LgccReceiverApp : public Application
{
  public:
    static TypeId GetTypeId ();

    LgccReceiverApp ();
    ~LgccReceiverApp () override;

    void SetPort (uint16_t port);

    uint64_t GetTotalRx () const;
    TracedCallback<Ptr<const Packet>, const Address&> m_rxTrace;

  protected:
    void StartApplication () override;
    void StopApplication () override;

  private:
    void HandleRead (Ptr<Socket> socket);

    uint16_t m_port;
    Ptr<Socket> m_socket;
    uint64_t m_totalRx;
};

} // namespace ns3

#endif // LGCC_RECEIVER_H
