// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * LGCC Congestion Control for ns-3 (packet-level)
 *
 * Implements the LGCC primal-dual rate update algorithm.
 * Blueprint: OMNeT++ LGCC2.cc
 */

#include "tcp-lgcc.h"

#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/string.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("TcpLgcc");
NS_OBJECT_ENSURE_REGISTERED(TcpLgcc);

// Static global carrying capacity (0 = disabled, use per-socket value)
double TcpLgcc::s_globalCarryingCap = 0;

void
TcpLgcc::SetGlobalCarryingCapacity(double capBps)
{
    s_globalCarryingCap = capBps;
}

double
TcpLgcc::GetGlobalCarryingCapacity()
{
    return s_globalCarryingCap;
}

TypeId
TcpLgcc::GetTypeId()
{
    static TypeId tid = TypeId("ns3::TcpLgcc")
                            .SetParent<TcpCongestionOps>()
                            .AddConstructor<TcpLgcc>()
                            .SetGroupName("Internet")
                            .AddAttribute("LinkRateBps",
                                          "Link rate in bits per second",
                                          DoubleValue(20e9),
                                          MakeDoubleAccessor(&TcpLgcc::m_linkRateBps),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("Phi1",
                                          "LGC base phi_1",
                                          DoubleValue(10.0),
                                          MakeDoubleAccessor(&TcpLgcc::m_phi1),
                                          MakeDoubleChecker<double>(1.01))
                            .AddAttribute("Phi2",
                                          "Deflation base phi_2",
                                          DoubleValue(10.0),
                                          MakeDoubleAccessor(&TcpLgcc::m_phi2),
                                          MakeDoubleChecker<double>(1.01))
                            .AddAttribute("GammaInit",
                                          "Initial (aggressive) step size",
                                          DoubleValue(0.5),
                                          MakeDoubleAccessor(&TcpLgcc::m_gammaInit),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("GammaConv",
                                          "Converged (conservative) step size",
                                          DoubleValue(0.05),
                                          MakeDoubleAccessor(&TcpLgcc::m_gammaConv),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("AlphaEwma",
                                          "EWMA smoothing factor for ECN fraction (0=raw)",
                                          DoubleValue(0.0),
                                          MakeDoubleAccessor(&TcpLgcc::m_alphaEwma),
                                          MakeDoubleChecker<double>(0, 1))
                            .AddAttribute("UsePacing",
                                          "Enable pacing (LGCC2 mode)",
                                          BooleanValue(true),
                                          MakeBooleanAccessor(&TcpLgcc::m_usePacing),
                                          MakeBooleanChecker())
                            .AddAttribute("Method",
                                          "Rate update method: Primal, Dual1, or Dual2",
                                          StringValue("Dual2"),
                                          MakeStringAccessor(&TcpLgcc::m_method),
                                          MakeStringChecker())
                            .AddAttribute("NearThresh",
                                          "Near-convergence fraction of k (LGCC2.cc 0.015)",
                                          DoubleValue(0.015),
                                          MakeDoubleAccessor(&TcpLgcc::m_nearThresh),
                                          MakeDoubleChecker<double>(0))
                            .AddTraceSource("LgccRateUpdate",
                                            "Trace LGCC rate updates (rate, carryingCap, load)",
                                            MakeTraceSourceAccessor(&TcpLgcc::m_traceRateUpdate),
                                            "ns3::TcpLgcc::RateUpdateTracedCallback");
    return tid;
}

TcpLgcc::TcpLgcc()
    : TcpCongestionOps(),
      m_lgccRate(0),
      m_lgccCarryingCap(0),
      m_lgccLoad(0),
      m_lgccCalcLoad(0),
      m_gamma(0.5),
      m_gammaInit(0.5),
      m_gammaConv(0.05),
      m_phi1(10.0),
      m_phi2(10.0),
      m_alphaEwma(0.0),
      m_linkRateBps(20e9),
      m_xMin(0),
      m_ackedBytesEcn(0),
      m_ackedBytesTotal(0),
      m_nextSeq(SequenceNumber32(0)),
      m_nextSeqFlag(false),
      m_ceState(false),
      m_delayedAckReserved(false),
      m_priorRcvNxt(SequenceNumber32(0)),
      m_priorRcvNxtFlag(false),
      m_lgccCntr(0),
      m_firstEcnSeen(false),
      m_usePacing(true),
      m_minRtt(Time::Max()),
      m_minRttExpired(false),
      m_method("Dual2"),
      m_nearThresh(0.015)
{
    NS_LOG_FUNCTION(this);
    std::fill(std::begin(m_ecnWinMarked), std::end(m_ecnWinMarked), 0.0);
    std::fill(std::begin(m_ecnWinTotal), std::end(m_ecnWinTotal), 0.0);
}

TcpLgcc::TcpLgcc(const TcpLgcc& sock)
    : TcpCongestionOps(sock),
      m_lgccRate(sock.m_lgccRate),
      m_lgccCarryingCap(sock.m_lgccCarryingCap),
      m_lgccLoad(sock.m_lgccLoad),
      m_lgccCalcLoad(sock.m_lgccCalcLoad),
      m_gamma(sock.m_gamma),
      m_gammaInit(sock.m_gammaInit),
      m_gammaConv(sock.m_gammaConv),
      m_phi1(sock.m_phi1),
      m_phi2(sock.m_phi2),
      m_alphaEwma(sock.m_alphaEwma),
      m_linkRateBps(sock.m_linkRateBps),
      m_xMin(sock.m_xMin),
      m_ackedBytesEcn(sock.m_ackedBytesEcn),
      m_ackedBytesTotal(sock.m_ackedBytesTotal),
      m_nextSeq(sock.m_nextSeq),
      m_nextSeqFlag(sock.m_nextSeqFlag),
      m_ceState(sock.m_ceState),
      m_delayedAckReserved(sock.m_delayedAckReserved),
      m_priorRcvNxt(sock.m_priorRcvNxt),
      m_priorRcvNxtFlag(sock.m_priorRcvNxtFlag),
      m_lgccCntr(sock.m_lgccCntr),
      m_firstEcnSeen(sock.m_firstEcnSeen),
      m_usePacing(sock.m_usePacing),
      m_minRtt(sock.m_minRtt),
      m_minRttExpired(sock.m_minRttExpired),
      m_method(sock.m_method),
      m_nearThresh(sock.m_nearThresh)
{
    NS_LOG_FUNCTION(this);
    std::copy(std::begin(sock.m_ecnWinMarked), std::end(sock.m_ecnWinMarked), m_ecnWinMarked);
    std::copy(std::begin(sock.m_ecnWinTotal), std::end(sock.m_ecnWinTotal), m_ecnWinTotal);
}

TcpLgcc::~TcpLgcc()
{
    NS_LOG_FUNCTION(this);
}

std::string
TcpLgcc::GetName() const
{
    return "TcpLgcc";
}

Ptr<TcpCongestionOps>
TcpLgcc::Fork()
{
    NS_LOG_FUNCTION(this);
    return CopyObject<TcpLgcc>(this);
}

void
TcpLgcc::Init(Ptr<TcpSocketState> tcb)
{
    NS_LOG_FUNCTION(this << tcb);

    // Enable ECN in DCTCP mode (per-packet CE feedback)
    tcb->m_useEcn = TcpSocketState::On;
    tcb->m_ecnMode = TcpSocketState::DctcpEcn;
    tcb->m_ectCodePoint = TcpSocketState::Ect0;

    // Enable pacing (LGCC is rate-based like BBR)
    if (m_usePacing)
    {
        tcb->m_pacing = true;
        tcb->m_pacingRate = DataRate(static_cast<uint64_t>(m_linkRateBps));
        tcb->m_maxPacingRate = DataRate(static_cast<uint64_t>(m_linkRateBps));
    }

    // Initialize LGCC state — match LGCC2.cc initialization
    m_lgccRate = m_linkRateBps * 0.5; // Start at half link rate
    m_lgccCarryingCap = m_linkRateBps;
    m_lgccLoad = 0.0;
    m_lgccCalcLoad = 0.0;
    m_gamma = m_gammaInit;
    m_xMin = m_linkRateBps * 0.001;
    m_lgccCntr = 0;
    m_firstEcnSeen = false;
    std::fill(std::begin(m_ecnWinMarked), std::end(m_ecnWinMarked), 0.0);
    std::fill(std::begin(m_ecnWinTotal), std::end(m_ecnWinTotal), 0.0);

    // Set initial cwnd large enough not to limit pacing
    // (LGCC is rate-controlled, cwnd should not be the bottleneck)
    tcb->m_cWnd = tcb->m_segmentSize * 1000;
    tcb->m_ssThresh = tcb->m_segmentSize * 1000;
    tcb->m_initialCWnd = 1000;

    NS_LOG_INFO("TcpLgcc::Init rate=" << m_lgccRate << " k=" << m_lgccCarryingCap
                                      << " linkRate=" << m_linkRateBps);
}

bool
TcpLgcc::HasCongControl() const
{
    return true; // We use CongControl() for rate-based sending
}

// ============================================================
//  Core LGCC rate update — Paper Eq. 14 / LGCC2.cc:268
// ============================================================

double
TcpLgcc::ComputeDualEstimate() const
{
    // Dual estimate using per-window load (m_lgccLoad)
    // Paper Eq. 15: xHat = k * exp(log(1-p̂) * log(φ₁) / log(φ₂))
    if (m_lgccLoad >= 1.0 || m_lgccCarryingCap <= 0)
    {
        return m_xMin;
    }
    double logRatio = std::log(1.0 - m_lgccLoad) * std::log(m_phi1) / std::log(m_phi2);
    double xHat = m_lgccCarryingCap * std::exp(logRatio);
    return std::max(m_xMin, xHat);
}

double
TcpLgcc::ComputeDualEstimateSmoothed() const
{
    // Dual estimate using sliding-window smoothed load (m_lgccCalcLoad)
    // Used for adaptive gamma computation in LGCC2.cc
    if (m_lgccCalcLoad >= 1.0 || m_lgccCarryingCap <= 0)
    {
        return m_xMin;
    }
    double logRatio = std::log(1.0 - m_lgccCalcLoad) * std::log(m_phi1) / std::log(m_phi2);
    double xHat = m_lgccCarryingCap * std::exp(logRatio);
    return std::max(m_xMin, xHat);
}

void
TcpLgcc::UpdateAdaptiveGamma()
{
    // OMNeT++ LGCC2.cc adaptive gamma (Algorithm 1)
    // Uses calcLoad (sliding window smoothed) to compute expRate,
    // then adjusts gamma based on distance from expRate to current rate.

    double expRate = ComputeDualEstimateSmoothed();  // from calcLoad
    double k = m_lgccCarryingCap;
    double thresh = m_nearThresh * k;  // 0.015 * k

    bool setBack = false;
    double oldGamma = m_gamma;

    if (m_lgccRate < expRate - thresh && expRate < k)
    {
        // Rate below equilibrium: speed up proportionally
        m_gamma = (expRate - m_lgccRate) / k;
    }
    else if (m_lgccRate > expRate + thresh)
    {
        // Rate above equilibrium: slow down, but only if primal direction is negative
        double pClamped = std::max(0.0, std::min(m_lgccLoad, 1.0 - 1e-12));
        double primalDir = -std::log(m_lgccRate / k) / std::log(m_phi1)
                         + std::log(1.0 - pClamped) / std::log(m_phi2);
        if (primalDir < 0)
        {
            m_gamma = (m_lgccRate - expRate) / k;
            setBack = true;
        }
    }
    else if (expRate < k)
    {
        // Near convergence: use conservative step
        m_gamma = m_gammaConv;
    }

    // Boost when no congestion detected (LGCC2.cc: calcLoad==0 → r += r*0.1)
    if (m_lgccCalcLoad == 0)
    {
        m_gamma += m_gamma * 0.1;
    }

    // Clamp gamma to [rConv, rInit]
    m_gamma = std::max(m_gammaConv, std::min(m_gamma, m_gammaInit));

    // Slow-start phase: first 5 windows use rInit (LGCC2.cc lgcc_cntr<=5)
    if (m_lgccCntr <= 5)
    {
        if (m_ackedBytesEcn > 0 || m_firstEcnSeen)
        {
            // Once ECN is seen, use calcLoad as load
            m_lgccLoad = m_lgccCalcLoad;
            m_firstEcnSeen = true;
        }
        else
        {
            m_lgccLoad = 0;
        }
        m_gamma = m_gammaInit;
        m_lgccCntr++;
    }

    NS_LOG_INFO("AdaptiveGamma: γ=" << m_gamma << " expRate=" << expRate
                                     << " calcLoad=" << m_lgccCalcLoad
                                     << " cntr=" << m_lgccCntr);
    (void)setBack; // setBack used in OMNeT++ to restore gamma; here we don't need it
    (void)oldGamma;
}

void
TcpLgcc::UpdateLgccRate()
{
    // Sync carrying capacity from global channel update if available
    double oldCarryingCap = m_lgccCarryingCap;

    if (s_globalCarryingCap > 0)
    {
        // Match LGCC2.cc: carryingCap = min(recvCarryingCap, maxLinkRate * 0.99)
        double maxLinkRate = m_linkRateBps * 0.99;
        double recvCap = s_globalCarryingCap;
        m_lgccCarryingCap = std::min(recvCap, maxLinkRate);
        m_xMin = m_lgccCarryingCap * 0.001;
    }

    if (m_lgccCarryingCap <= 0 || m_lgccRate <= 0)
    {
        return;
    }

    // Clamp load to (0, 1) to avoid log(0)
    double pClamped = std::max(0.0, std::min(m_lgccLoad, 1.0 - 1e-12));
    double k = m_lgccCarryingCap;

    // Primal rate: x_new = x * γ * (log_φ₂(1-p̂) - log_φ₁(x/k)) + x
    double primalRate = m_lgccRate * m_gamma
        * (-std::log(m_lgccRate / k) / std::log(m_phi1)
           + std::log(1.0 - pClamped) / std::log(m_phi2))
        + m_lgccRate;

    // Dual rate: xHat = k * exp(log(1-p̂) * log(φ₁) / log(φ₂))
    double dualRate = ComputeDualEstimate();

    // Method selection — LGCC2.cc:280-289
    if (m_method == "Primal")
    {
        m_lgccRate = primalRate;
    }
    else if (m_method == "Dual1")
    {
        if (dualRate > 2.0 * m_lgccRate)
        {
            m_lgccRate *= 2.0;
        }
        else
        {
            m_lgccRate = dualRate;
        }
    }
    else // "Dual2" — default
    {
        if (primalRate < m_lgccRate)
        {
            m_lgccRate = dualRate;
        }
        else
        {
            m_lgccRate = primalRate;
        }
    }

    // applyNewRate: clamp rate to [xMin, maxLinkRate*0.99]
    double maxLinkRate = m_linkRateBps * 0.99;
    if (m_lgccRate < 0)
    {
        m_lgccRate = m_xMin;
    }
    m_lgccRate = std::max(m_xMin, std::min(m_lgccRate, maxLinkRate));

    // LGCC2.cc: if carrying cap decreased and past slow-start, snap to dualRate*0.99
    if (oldCarryingCap > m_lgccCarryingCap && m_lgccCntr > 1)
    {
        if (m_lgccRate > dualRate * 0.99)
        {
            m_lgccRate = dualRate * 0.99;
            m_lgccRate = std::max(m_xMin, std::min(m_lgccRate, maxLinkRate));
        }
    }

    NS_LOG_INFO("LGCC rate update: x=" << m_lgccRate << " k=" << m_lgccCarryingCap
                                       << " p=" << m_lgccLoad << " γ=" << m_gamma
                                       << " method=" << m_method);
}

// ============================================================
//  CongControl — called on each ACK, sets pacing rate
// ============================================================

void
TcpLgcc::CongControl(Ptr<TcpSocketState> tcb,
                     const TcpRateOps::TcpRateConnection& /* rc */,
                     const TcpRateOps::TcpRateSample& /* rs */)
{
    NS_LOG_FUNCTION(this << tcb);

    // Set pacing rate from LGCC computed rate
    if (m_usePacing && m_lgccRate > 0)
    {
        DataRate newRate(static_cast<uint64_t>(m_lgccRate));
        tcb->m_pacingRate = newRate;

        NS_LOG_INFO("TcpLgcc pacing rate set to " << m_lgccRate << " bps");
    }

    // Keep cwnd large enough to never be the bottleneck
    // BDP = rate * minRtt, with some headroom
    if (m_minRtt < Time::Max() && m_lgccRate > 0)
    {
        double bdpBytes = m_lgccRate * m_minRtt.GetSeconds() / 8.0;
        uint32_t targetCwnd = static_cast<uint32_t>(bdpBytes * 2.0);
        targetCwnd = std::max(targetCwnd, 10 * tcb->m_segmentSize);
        tcb->m_cWnd = targetCwnd;
    }

    m_traceRateUpdate(m_lgccRate, m_lgccCarryingCap, m_lgccLoad);
}

// ============================================================
//  PktsAcked — ECN fraction measurement + LGCC rate update
//  Blueprint: LGCC2.cc processAckRate() + TcpDctcp::PktsAcked
// ============================================================

void
TcpLgcc::PktsAcked(Ptr<TcpSocketState> tcb, uint32_t segmentsAcked, const Time& rtt)
{
    NS_LOG_FUNCTION(this << tcb << segmentsAcked << rtt);

    // Track minRtt
    if (rtt > Time(0) && rtt < m_minRtt)
    {
        m_minRtt = rtt;
    }

    // Count ECN-marked bytes (DCTCP-style per-window tracking)
    // Matches LGCC2.cc receivedDataAck: dctcp_total++, if ece dctcp_marked++
    m_ackedBytesTotal += segmentsAcked * tcb->m_segmentSize;
    if (tcb->m_ecnState == TcpSocketState::ECN_ECE_RCVD)
    {
        m_ackedBytesEcn += segmentsAcked * tcb->m_segmentSize;
    }

    // Initialize observation window
    if (!m_nextSeqFlag)
    {
        m_nextSeq = tcb->m_nextTxSequence;
        m_nextSeqFlag = true;
    }

    // End of observation window — match LGCC2.cc processRateUpdateTimer
    if (tcb->m_lastAckedSeq >= m_nextSeq)
    {
        // --- Sliding window update (LGCC2.cc:198-214) ---
        // Shift window arrays left, push current counts into last slot
        for (int i = 0; i < LGCC_WIN_SIZE - 1; i++)
        {
            m_ecnWinMarked[i] = m_ecnWinMarked[i + 1];
            m_ecnWinTotal[i] = m_ecnWinTotal[i + 1];
        }
        m_ecnWinMarked[LGCC_WIN_SIZE - 1] = static_cast<double>(m_ackedBytesEcn);
        m_ecnWinTotal[LGCC_WIN_SIZE - 1] = static_cast<double>(m_ackedBytesTotal);

        // Compute calcLoad: smoothed ECN fraction over entire sliding window
        double sumEcn = 0, sumTotal = 0;
        for (int i = 0; i < LGCC_WIN_SIZE; i++)
        {
            sumEcn += m_ecnWinMarked[i];
            sumTotal += m_ecnWinTotal[i];
        }
        m_lgccCalcLoad = (sumTotal != 0) ? (sumEcn / sumTotal) : 0.0;

        // Compute per-window load (from latest window only)
        double latestTotal = m_ecnWinTotal[LGCC_WIN_SIZE - 1];
        double latestMarked = m_ecnWinMarked[LGCC_WIN_SIZE - 1];
        m_lgccLoad = (latestTotal != 0) ? (latestMarked / latestTotal) : 0.0;

        // Clamp to 0.991 max (LGCC2.cc:223-224)
        if (m_lgccLoad >= 1.0)
        {
            m_lgccLoad = 0.991;
        }
        if (m_lgccCalcLoad >= 1.0)
        {
            m_lgccCalcLoad = 0.991;
        }

        NS_LOG_INFO("ECN window: load=" << m_lgccLoad << " calcLoad=" << m_lgccCalcLoad
                                        << " ecnBytes=" << m_ackedBytesEcn
                                        << " totalBytes=" << m_ackedBytesTotal);

        // Update adaptive gamma (uses m_lgccCalcLoad internally)
        UpdateAdaptiveGamma();

        // Perform LGCC rate update (primal/dual method selection)
        UpdateLgccRate();

        // Reset observation window counters
        ResetWindow(tcb);
    }
}

void
TcpLgcc::ResetWindow(Ptr<TcpSocketState> tcb)
{
    m_nextSeq = tcb->m_nextTxSequence;
    m_ackedBytesEcn = 0;
    m_ackedBytesTotal = 0;
}

// ============================================================
//  GetSsThresh — on loss, halve rate (conservative)
// ============================================================

uint32_t
TcpLgcc::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    NS_LOG_FUNCTION(this << tcb << bytesInFlight);
    // On loss, reduce rate by half (like DCTCP with alpha=1)
    m_lgccRate = std::max(m_xMin, m_lgccRate * 0.5);
    return std::max(2 * tcb->m_segmentSize, tcb->m_cWnd.Get() / 2);
}

void
TcpLgcc::CongestionStateSet(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCongState_t newState)
{
    NS_LOG_FUNCTION(this << tcb << newState);
    // If entering recovery, we already handled rate reduction in GetSsThresh
}

// ============================================================
//  ECN CE state tracking — from TcpDctcp
// ============================================================

void
TcpLgcc::CeState0to1(Ptr<TcpSocketState> tcb)
{
    NS_LOG_FUNCTION(this << tcb);
    if (!m_ceState && m_delayedAckReserved && m_priorRcvNxtFlag)
    {
        SequenceNumber32 tmpRcvNxt = tcb->m_rxBuffer->NextRxSequence();
        tcb->m_rxBuffer->SetNextRxSequence(m_priorRcvNxt);
        tcb->m_sendEmptyPacketCallback(TcpHeader::ACK);
        tcb->m_rxBuffer->SetNextRxSequence(tmpRcvNxt);
    }
    if (!m_priorRcvNxtFlag)
    {
        m_priorRcvNxtFlag = true;
    }
    m_priorRcvNxt = tcb->m_rxBuffer->NextRxSequence();
    m_ceState = true;
    tcb->m_ecnState = TcpSocketState::ECN_CE_RCVD;
}

void
TcpLgcc::CeState1to0(Ptr<TcpSocketState> tcb)
{
    NS_LOG_FUNCTION(this << tcb);
    if (m_ceState && m_delayedAckReserved && m_priorRcvNxtFlag)
    {
        SequenceNumber32 tmpRcvNxt = tcb->m_rxBuffer->NextRxSequence();
        tcb->m_rxBuffer->SetNextRxSequence(m_priorRcvNxt);
        tcb->m_sendEmptyPacketCallback(TcpHeader::ACK | TcpHeader::ECE);
        tcb->m_rxBuffer->SetNextRxSequence(tmpRcvNxt);
    }
    if (!m_priorRcvNxtFlag)
    {
        m_priorRcvNxtFlag = true;
    }
    m_priorRcvNxt = tcb->m_rxBuffer->NextRxSequence();
    m_ceState = false;
    if (tcb->m_ecnState.Get() == TcpSocketState::ECN_CE_RCVD ||
        tcb->m_ecnState.Get() == TcpSocketState::ECN_SENDING_ECE)
    {
        tcb->m_ecnState = TcpSocketState::ECN_IDLE;
    }
}

void
TcpLgcc::UpdateAckReserved(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event)
{
    NS_LOG_FUNCTION(this << tcb << event);
    switch (event)
    {
    case TcpSocketState::CA_EVENT_DELAYED_ACK:
        m_delayedAckReserved = true;
        break;
    case TcpSocketState::CA_EVENT_NON_DELAYED_ACK:
        m_delayedAckReserved = false;
        break;
    default:
        break;
    }
}

void
TcpLgcc::CwndEvent(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event)
{
    NS_LOG_FUNCTION(this << tcb << event);
    switch (event)
    {
    case TcpSocketState::CA_EVENT_ECN_IS_CE:
        CeState0to1(tcb);
        break;
    case TcpSocketState::CA_EVENT_ECN_NO_CE:
        CeState1to0(tcb);
        break;
    case TcpSocketState::CA_EVENT_DELAYED_ACK:
    case TcpSocketState::CA_EVENT_NON_DELAYED_ACK:
        UpdateAckReserved(tcb, event);
        break;
    default:
        break;
    }
}

} // namespace ns3
