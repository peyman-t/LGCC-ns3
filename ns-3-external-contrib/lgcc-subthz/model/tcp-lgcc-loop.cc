// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * TcpLgccLoop: paper-faithful LGCC sender (Algorithm 1).
 * Derived from tcp-lgcc.cc; differs only in x_init and EWMA p_hat.
 */

#include "tcp-lgcc-loop.h"

#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/string.h"
#include "ns3/uinteger.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("TcpLgccLoop");
NS_OBJECT_ENSURE_REGISTERED(TcpLgccLoop);

double TcpLgccLoop::s_globalCarryingCap = 0;
std::ostream* TcpLgccLoop::s_diagStream = nullptr;
std::function<void(std::ostream&)> TcpLgccLoop::s_queueCol = nullptr;
uint32_t TcpLgccLoop::s_flowCounter = 0;

void
TcpLgccLoop::SetGlobalCarryingCapacity(double capBps)
{
    s_globalCarryingCap = capBps;
}

double
TcpLgccLoop::GetGlobalCarryingCapacity()
{
    return s_globalCarryingCap;
}

void
TcpLgccLoop::SetDiagStream(std::ostream* os)
{
    s_diagStream = os;
    s_flowCounter = 0;
}

void
TcpLgccLoop::SetQueueColumnWriter(std::function<void(std::ostream&)> fn)
{
    s_queueCol = std::move(fn);
}

TypeId
TcpLgccLoop::GetTypeId()
{
    static TypeId tid = TypeId("ns3::TcpLgccLoop")
                            .SetParent<TcpCongestionOps>()
                            .AddConstructor<TcpLgccLoop>()
                            .SetGroupName("Internet")
                            .AddAttribute("LinkRateBps",
                                          "Link rate in bits per second (k clamp)",
                                          DoubleValue(20e9),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_linkRateBps),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("Phi1",
                                          "LGC base phi_1",
                                          DoubleValue(10.0),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_phi1),
                                          MakeDoubleChecker<double>(1.01))
                            .AddAttribute("Phi2",
                                          "Deflation base phi_2 (OMNeT++ ini lgccPhi2; "
                                          "phi2 < phi1 = deflation, the standard config)",
                                          DoubleValue(5.0),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_phi2),
                                          MakeDoubleChecker<double>(1.01))
                            .AddAttribute("AdaptiveGamma",
                                          "OMNeT++ lgccAdaptiveR: adapt the step size toward "
                                          "the dual estimate; false = fixed gamma = GammaInit",
                                          BooleanValue(true),
                                          MakeBooleanAccessor(&TcpLgccLoop::m_adaptiveGamma),
                                          MakeBooleanChecker())
                            .AddAttribute("GammaInit",
                                          "Initial (aggressive) step size",
                                          DoubleValue(0.5),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_gammaInit),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("GammaConv",
                                          "Converged (conservative) step size",
                                          DoubleValue(0.05),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_gammaConv),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("AlphaEwma",
                                          "Optional EWMA smoothing for p_hat; 0 = window-based "
                                          "(latest window, faithful to OMNeT++ lgcc_load)",
                                          DoubleValue(0.0),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_alphaEwma),
                                          MakeDoubleChecker<double>(0, 1))
                            .AddAttribute("InitCwnd",
                                          "Initial window (segments) that sizes x_init "
                                          "(OMNeT++: 2 segments per minRTT)",
                                          UintegerValue(2),
                                          MakeUintegerAccessor(&TcpLgccLoop::m_initCwnd),
                                          MakeUintegerChecker<uint32_t>(1))
                            .AddAttribute("InitRateBps",
                                          "Explicit x_init in bps (0 = derive from InitCwnd/minRTT)",
                                          DoubleValue(0.0),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_initRateBps),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("UsePacing",
                                          "Enable pacing",
                                          BooleanValue(true),
                                          MakeBooleanAccessor(&TcpLgccLoop::m_usePacing),
                                          MakeBooleanChecker())
                            .AddAttribute("Method",
                                          "Rate update method: Primal, Dual1, Dual2, or "
                                          "PrimalDual (primal for increase and gradual "
                                          "decrease; dual snap only on sudden cap drop)",
                                          StringValue("Dual2"),
                                          MakeStringAccessor(&TcpLgccLoop::m_method),
                                          MakeStringChecker())
                            .AddAttribute("EcnCwrResponse",
                                          "Additional DCTCP-style rate cut on the CWR path "
                                          "(double-counts marking; off = marks feed p_hat "
                                          "only, OMNeT++ semantics)",
                                          BooleanValue(false),
                                          MakeBooleanAccessor(&TcpLgccLoop::m_ecnCwrResponse),
                                          MakeBooleanChecker())
                            .AddAttribute("AppLimitedGuard",
                                          "Do not grow the rate in a window whose actual "
                                          "delivered throughput stayed below 70% of the "
                                          "current rate (app-limited: p_hat carries no "
                                          "congestion information; RFC 7661 practice). "
                                          "Essential for relay loops where supply is "
                                          "bounded by the previous loop.",
                                          BooleanValue(true),
                                          MakeBooleanAccessor(&TcpLgccLoop::m_appLimitedGuard),
                                          MakeBooleanChecker())
                            .AddAttribute("UseRwndCap",
                                          "Take the carrying capacity from the peer's "
                                          "advertised window (k = rwnd * 8 bits/s, OMNeT++ "
                                          "recvCarryingCap) instead of the global static",
                                          BooleanValue(false),
                                          MakeBooleanAccessor(&TcpLgccLoop::m_useRwndCap),
                                          MakeBooleanChecker())
                            .AddAttribute("SuddenDropThresh",
                                          "PrimalDual: a per-ACK carrying-capacity decrease "
                                          "is 'sudden' (dual snap) when newCap < thresh * "
                                          "prevCap (0.5 = drop of more than 50%)",
                                          DoubleValue(0.5),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_dropThresh),
                                          MakeDoubleChecker<double>(0, 1))
                            .AddAttribute("NearThresh",
                                          "Near-convergence fraction of k",
                                          DoubleValue(0.015),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_nearThresh),
                                          MakeDoubleChecker<double>(0))
                            .AddAttribute("MaxBackoffFactor",
                                          "Lower bound on rate per ECN update as a fraction of the "
                                          "previous rate (0=disabled; bypassed on capacity drop)",
                                          DoubleValue(0.5),
                                          MakeDoubleAccessor(&TcpLgccLoop::m_maxBackoff),
                                          MakeDoubleChecker<double>(0, 1))
                            .AddTraceSource("LgccRateUpdate",
                                            "Trace LGCC rate updates (rate, carryingCap, load)",
                                            MakeTraceSourceAccessor(&TcpLgccLoop::m_traceRateUpdate),
                                            "ns3::TcpLgccLoop::RateUpdateTracedCallback");
    return tid;
}

TcpLgccLoop::TcpLgccLoop()
    : TcpCongestionOps(),
      m_lgccRate(0),
      m_lgccCarryingCap(0),
      m_lgccLoad(0),
      m_lgccCalcLoad(0),
      m_gamma(0.5),
      m_gammaInit(0.5),
      m_gammaConv(0.05),
      m_phi1(10.0),
      m_phi2(5.0),
      m_adaptiveGamma(true),
      m_alphaEwma(0.0),
      m_linkRateBps(20e9),
      m_xMin(0),
      m_initCwnd(2),
      m_initRateBps(0.0),
      m_rateInitDone(false),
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
      m_lastCalcTime(Seconds(0)),
      m_method("Dual2"),
      m_dropThresh(0.5),
      m_useRwndCap(false),
      m_ecnCwrResponse(false),
      m_appLimitedGuard(true),
      m_windowActualBps(0),
      m_lastAppGuardClamped(false),
      m_nearThresh(0.015),
      m_maxBackoff(0.5),
      m_lastBackoffClamped(false),
      m_flowId(0),
      m_flowIdAssigned(false)
{
    NS_LOG_FUNCTION(this);
    std::fill(std::begin(m_ecnWinMarked), std::end(m_ecnWinMarked), 0.0);
    std::fill(std::begin(m_ecnWinTotal), std::end(m_ecnWinTotal), 0.0);
}

TcpLgccLoop::TcpLgccLoop(const TcpLgccLoop& sock)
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
      m_adaptiveGamma(sock.m_adaptiveGamma),
      m_alphaEwma(sock.m_alphaEwma),
      m_linkRateBps(sock.m_linkRateBps),
      m_xMin(sock.m_xMin),
      m_initCwnd(sock.m_initCwnd),
      m_initRateBps(sock.m_initRateBps),
      m_rateInitDone(sock.m_rateInitDone),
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
      m_lastCalcTime(sock.m_lastCalcTime),
      m_method(sock.m_method),
      m_dropThresh(sock.m_dropThresh),
      m_useRwndCap(sock.m_useRwndCap),
      m_ecnCwrResponse(sock.m_ecnCwrResponse),
      m_appLimitedGuard(sock.m_appLimitedGuard),
      m_windowActualBps(sock.m_windowActualBps),
      m_lastAppGuardClamped(sock.m_lastAppGuardClamped),
      m_nearThresh(sock.m_nearThresh),
      m_maxBackoff(sock.m_maxBackoff),
      m_lastBackoffClamped(sock.m_lastBackoffClamped),
      m_flowId(sock.m_flowId),
      m_flowIdAssigned(sock.m_flowIdAssigned)
{
    NS_LOG_FUNCTION(this);
    std::copy(std::begin(sock.m_ecnWinMarked), std::end(sock.m_ecnWinMarked), m_ecnWinMarked);
    std::copy(std::begin(sock.m_ecnWinTotal), std::end(sock.m_ecnWinTotal), m_ecnWinTotal);
}

TcpLgccLoop::~TcpLgccLoop()
{
    NS_LOG_FUNCTION(this);
}

std::string
TcpLgccLoop::GetName() const
{
    return "TcpLgccLoop";
}

Ptr<TcpCongestionOps>
TcpLgccLoop::Fork()
{
    NS_LOG_FUNCTION(this);
    return CopyObject<TcpLgccLoop>(this);
}

void
TcpLgccLoop::Init(Ptr<TcpSocketState> tcb)
{
    NS_LOG_FUNCTION(this << tcb);

    tcb->m_useEcn = TcpSocketState::On;
    tcb->m_ecnMode = TcpSocketState::DctcpEcn;
    tcb->m_ectCodePoint = TcpSocketState::Ect0;

    m_lgccCarryingCap = (s_globalCarryingCap > 0) ? s_globalCarryingCap : m_linkRateBps;
    m_xMin = m_lgccCarryingCap * 0.001;
    m_lgccLoad = 0.0;
    m_lgccCalcLoad = 0.0;
    m_gamma = m_gammaInit;
    m_lgccCntr = 0;
    m_firstEcnSeen = false;
    std::fill(std::begin(m_ecnWinMarked), std::end(m_ecnWinMarked), 0.0);
    std::fill(std::begin(m_ecnWinTotal), std::end(m_ecnWinTotal), 0.0);

    // --- Paper-faithful x_init (NOT 0.5 * link). -----------------------------
    // x_init ~ initial window worth of rate.  minRTT is unknown here, so use a
    // 1 ms bootstrap and refine at the first measured RTT in PktsAcked.
    if (m_initRateBps > 0.0)
    {
        m_lgccRate = m_initRateBps;
        m_rateInitDone = true;
    }
    else
    {
        m_lgccRate = m_initCwnd * tcb->m_segmentSize * 8.0 / 0.001; // 1 ms bootstrap
        m_rateInitDone = false;
    }
    m_lgccRate = std::max(m_lgccRate, m_xMin);

    if (m_usePacing)
    {
        tcb->m_pacing = true;
        tcb->m_pacingRate = DataRate(static_cast<uint64_t>(m_lgccRate));
        tcb->m_maxPacingRate = DataRate(static_cast<uint64_t>(m_linkRateBps));
    }

    // cwnd large so pacing (not cwnd) governs sending.
    tcb->m_cWnd = tcb->m_segmentSize * 1000;
    tcb->m_ssThresh = tcb->m_segmentSize * 1000;
    tcb->m_initialCWnd = m_initCwnd;

    NS_LOG_INFO("TcpLgccLoop::Init x_init=" << m_lgccRate << " k=" << m_lgccCarryingCap
                                            << " linkRate=" << m_linkRateBps);
}

bool
TcpLgccLoop::HasCongControl() const
{
    return true;
}

double
TcpLgccLoop::ComputeDualEstimate() const
{
    if (m_lgccLoad >= 1.0 || m_lgccCarryingCap <= 0)
    {
        return m_xMin;
    }
    double logRatio = std::log(1.0 - m_lgccLoad) * std::log(m_phi1) / std::log(m_phi2);
    double xHat = m_lgccCarryingCap * std::exp(logRatio);
    return std::max(m_xMin, xHat);
}

double
TcpLgccLoop::ComputeDualEstimateSmoothed() const
{
    if (m_lgccCalcLoad >= 1.0 || m_lgccCarryingCap <= 0)
    {
        return m_xMin;
    }
    double logRatio = std::log(1.0 - m_lgccCalcLoad) * std::log(m_phi1) / std::log(m_phi2);
    double xHat = m_lgccCarryingCap * std::exp(logRatio);
    return std::max(m_xMin, xHat);
}

void
TcpLgccLoop::UpdateAdaptiveGamma()
{
    double expRate = ComputeDualEstimateSmoothed();
    double k = m_lgccCarryingCap;
    double thresh = m_nearThresh * k;

    bool setBack = false;
    double oldGamma = m_gamma;

    if (m_lgccRate < expRate - thresh && expRate < k)
    {
        m_gamma = (expRate - m_lgccRate) / k;
    }
    else if (m_lgccRate > expRate + thresh)
    {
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
        m_gamma = m_gammaConv;
    }

    if (m_lgccCalcLoad == 0)
    {
        m_gamma += m_gamma * 0.1;
    }

    m_gamma = std::max(m_gammaConv, std::min(m_gamma, m_gammaInit));

    if (m_lgccCntr <= 5)
    {
        if (m_ackedBytesEcn > 0 || m_firstEcnSeen)
        {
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

    // OMNeT++: if (!lgccAdaptiveR) lgcc2_r = rInit  (fixed step size).
    if (!m_adaptiveGamma)
    {
        m_gamma = m_gammaInit;
    }

    (void)setBack;
    (void)oldGamma;
}

void
TcpLgccLoop::RefreshCarryingCap(Ptr<TcpSocketState> tcb)
{
    // OMNeT++: recvCarryingCap = snd_wnd * 8 (per ACK, from the advertised
    // window), clamped by min(phyRate, minLinkRate) * 0.99.  With UseRwndCap
    // the in-band path is used (relay/receiver encodes the next-loop rate in
    // rwnd); otherwise k arrives out-of-band via the global static
    // (single-loop emulation).  Clamp and per-ACK refresh timing identical.
    double cand = 0.0;
    if (m_useRwndCap && tcb && tcb->m_peerRwnd > 0)
    {
        cand = static_cast<double>(tcb->m_peerRwnd) * 8.0;
    }
    else if (s_globalCarryingCap > 0)
    {
        cand = s_globalCarryingCap;
    }
    if (cand > 0)
    {
        m_lgccCarryingCap = std::min(cand, m_linkRateBps * 0.99);
        m_xMin = m_lgccCarryingCap * 0.001;
    }
}

void
TcpLgccLoop::UpdateLgccRate()
{
    m_lastAppGuardClamped = false;
    m_lastBackoffClamped = false;
    if (m_lgccCarryingCap <= 0 || m_lgccRate <= 0)
    {
        return;
    }

    double rateBeforeUpdate = m_lgccRate;
    double pClamped = std::max(0.0, std::min(m_lgccLoad, 1.0 - 1e-12));
    double k = m_lgccCarryingCap;

    double primalRate = m_lgccRate * m_gamma
        * (-std::log(m_lgccRate / k) / std::log(m_phi1)
           + std::log(1.0 - pClamped) / std::log(m_phi2))
        + m_lgccRate;

    double dualRate = ComputeDualEstimate();

    if (m_method == "Primal" || m_method == "PrimalDual")
    {
        // PrimalDual: the primal controller handles increases AND gradual
        // decreases; the dual controller is reserved for sudden carrying-
        // capacity drops, handled per-ACK in PktsAcked (>50% rwnd drop).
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
    else // "Dual2"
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

    double maxLinkRate = m_linkRateBps * 0.99;
    if (m_lgccRate < 0)
    {
        m_lgccRate = m_xMin;
    }
    m_lgccRate = std::max(m_xMin, std::min(m_lgccRate, maxLinkRate));

    // App-limited guard: a window that delivered well below the control
    // rate did not test the network, so p_hat carries no congestion
    // information at that rate.  Growth is still allowed (a relay chain
    // must bootstrap: the next loop's rate IS this loop's supply), but
    // bounded by 2x the actually delivered throughput -- exponential
    // ramp, yet the advertised carrying capacity can never run more than
    // a factor 2 ahead of reality (a hard freeze deadlocks the cascade;
    // unbounded growth feeds fantasy rates upstream).  Decreases pass.
    if (m_appLimitedGuard && m_windowActualBps > 0 && m_lgccRate > rateBeforeUpdate)
    {
        double candidateRate = m_lgccRate;
        double fantasyCap = 2.0 * m_windowActualBps;
        m_lgccRate = (rateBeforeUpdate >= fantasyCap)
                         ? rateBeforeUpdate
                         : std::min(m_lgccRate, fantasyCap);
        m_lastAppGuardClamped = m_lgccRate + 1.0 < candidateRate;
    }

    // Carrying-capacity drops are handled per-ACK in PktsAcked (OMNeT++
    // fidelity); by the time this gated update runs, k is already current.
    if (m_maxBackoff > 0.0 && m_lgccRate < m_maxBackoff * rateBeforeUpdate)
    {
        // Normal ECN decrease: bound it so a single high-p_hat window can't
        // collapse the flow to x_min (packet-level deep-snap mitigation).
        m_lgccRate = std::max(m_xMin, std::min(m_maxBackoff * rateBeforeUpdate, maxLinkRate));
        m_lastBackoffClamped = true;
    }

    NS_LOG_INFO("LGCC rate update: x=" << m_lgccRate << " k=" << m_lgccCarryingCap
                                       << " p=" << m_lgccLoad << " gamma=" << m_gamma);
}

void
TcpLgccLoop::CongControl(Ptr<TcpSocketState> tcb,
                         const TcpRateOps::TcpRateConnection& /* rc */,
                         const TcpRateOps::TcpRateSample& /* rs */)
{
    NS_LOG_FUNCTION(this << tcb);

    if (m_usePacing && m_lgccRate > 0)
    {
        tcb->m_pacingRate = DataRate(static_cast<uint64_t>(m_lgccRate));
    }

    if (m_minRtt < Time::Max() && m_lgccRate > 0)
    {
        double bdpBytes = m_lgccRate * m_minRtt.GetSeconds() / 8.0;
        uint32_t targetCwnd = static_cast<uint32_t>(bdpBytes * 2.0);
        targetCwnd = std::max(targetCwnd, 10 * tcb->m_segmentSize);
        tcb->m_cWnd = targetCwnd;
    }

    m_traceRateUpdate(m_lgccRate, m_lgccCarryingCap, m_lgccLoad);
}

void
TcpLgccLoop::PktsAcked(Ptr<TcpSocketState> tcb, uint32_t segmentsAcked, const Time& rtt)
{
    NS_LOG_FUNCTION(this << tcb << segmentsAcked << rtt);

    if (rtt > Time(0) && rtt < m_minRtt)
    {
        m_minRtt = rtt;
    }

    // Paper-faithful x_init: size the initial rate from the initial window and
    // the first measured minRTT (x_init ~ initCwnd segments per RTT).
    if (!m_rateInitDone && m_minRtt < Time::Max() && m_minRtt > Time(0))
    {
        m_lgccRate = m_initCwnd * tcb->m_segmentSize * 8.0 / m_minRtt.GetSeconds();
        m_lgccRate = std::max(m_lgccRate, m_xMin);
        m_rateInitDone = true;
        m_lastCalcTime = Simulator::Now(); // start the first per-minRTT interval
        NS_LOG_INFO("TcpLgccLoop x_init sized to " << m_lgccRate << " bps (minRtt="
                                                   << m_minRtt.GetSeconds() << "s)");
    }

    m_ackedBytesTotal += segmentsAcked * tcb->m_segmentSize;
    if (tcb->m_ecnState == TcpSocketState::ECN_ECE_RCVD)
    {
        m_ackedBytesEcn += segmentsAcked * tcb->m_segmentSize;
    }

    // --- Per-ACK carrying-capacity refresh + drop snap (OMNeT++ fidelity) ---
    // LGCC2::processRateUpdateTimer runs on EVERY ACK: it re-reads k from the
    // ACK's advertised window and, if k decreased while the rate sits above
    // the dual estimate, snaps the rate down to dual*0.99 immediately --
    // without waiting for the per-minRTT gated update (LGCC2.cc lines
    // 290-295).  Methods Primal/Dual1/Dual2 snap on ANY decrease (OMNeT++);
    // PrimalDual snaps only on a SUDDEN drop (newCap < thresh * prevCap,
    // default >50%), leaving gradual decreases to the primal controller.
    if (m_rateInitDone && m_lgccCntr > 1)
    {
        double oldCap = m_lgccCarryingCap;
        RefreshCarryingCap(tcb);
        if (oldCap > m_lgccCarryingCap)
        {
            bool sudden = (m_lgccCarryingCap < m_dropThresh * oldCap);
            if (m_method != "PrimalDual" || sudden)
            {
                double dualRate = ComputeDualEstimate();
                if (m_lgccRate > dualRate * 0.99)
                {
                    double maxLinkRate = m_linkRateBps * 0.99;
                    m_lgccRate = std::max(m_xMin, std::min(dualRate * 0.99, maxLinkRate));
                    NS_LOG_INFO("LGCC cap-drop snap: k " << oldCap << " -> "
                                                         << m_lgccCarryingCap
                                                         << " x=" << m_lgccRate
                                                         << (sudden ? " (sudden)" : ""));
                }
            }
        }
        else if (m_method == "PrimalDual" && oldCap > 0 &&
                 m_lgccCarryingCap * m_dropThresh > oldCap)
        {
            // Sudden capacity RISE (mirror of the drop snap, e.g. blockage
            // ends): the dual estimate with the current p_hat already equals
            // the correct share at the new k, so jump there instead of
            // grinding up through primal growth (recovery in ~1 RTT instead
            // of hundreds of windows).  Most accurate under relay marking,
            // where p_hat is pinned at the equilibrium during the outage.
            double dualRate = ComputeDualEstimate();
            if (dualRate > m_lgccRate)
            {
                m_lgccRate = std::min(dualRate, m_linkRateBps * 0.99);
                NS_LOG_INFO("LGCC cap-rise snap: k " << oldCap << " -> "
                                                     << m_lgccCarryingCap
                                                     << " x=" << m_lgccRate);
            }
        }
    }
    else if (m_rateInitDone)
    {
        RefreshCarryingCap(tcb);
    }

    // Rate update is gated per minRTT (OMNeT++: now - dctcp_lastCalcTime >=
    // minrtt).  Marks accumulate every ACK above; once a full minRTT has
    // elapsed we push one window entry and recompute, so p_hat reflects the
    // average marking over an RTT rather than a single noisy ACK-flight.
    if (m_rateInitDone && (Simulator::Now() - m_lastCalcTime) >= m_minRtt)
    {
        double windowDur = (Simulator::Now() - m_lastCalcTime).GetSeconds();
        m_windowActualBps = (windowDur > 0) ? m_ackedBytesTotal * 8.0 / windowDur : 0.0;
        m_lastCalcTime = Simulator::Now();
        for (int i = 0; i < LGCC_WIN_SIZE - 1; i++)
        {
            m_ecnWinMarked[i] = m_ecnWinMarked[i + 1];
            m_ecnWinTotal[i] = m_ecnWinTotal[i + 1];
        }
        m_ecnWinMarked[LGCC_WIN_SIZE - 1] = static_cast<double>(m_ackedBytesEcn);
        m_ecnWinTotal[LGCC_WIN_SIZE - 1] = static_cast<double>(m_ackedBytesTotal);

        double sumEcn = 0, sumTotal = 0;
        for (int i = 0; i < LGCC_WIN_SIZE; i++)
        {
            sumEcn += m_ecnWinMarked[i];
            sumTotal += m_ecnWinTotal[i];
        }
        m_lgccCalcLoad = (sumTotal != 0) ? (sumEcn / sumTotal) : 0.0;

        // --- p_hat: window-based tracking (OMNeT++ lgcc_load = latest window). ---
        // The latest single window is the reactive signal fed to primal/dual;
        // calcLoad (sum over winSize) above is the smoothed signal for adaptive
        // gamma.  AlphaEwma>0 optionally re-enables the old EWMA (slower).
        double latestTotal = m_ecnWinTotal[LGCC_WIN_SIZE - 1];
        double latestMarked = m_ecnWinMarked[LGCC_WIN_SIZE - 1];
        double m = (latestTotal != 0) ? (latestMarked / latestTotal) : 0.0;
        if (m_alphaEwma > 0.0)
        {
            m_lgccLoad = (1.0 - m_alphaEwma) * m_lgccLoad + m_alphaEwma * m;
        }
        else
        {
            m_lgccLoad = m;
        }

        if (m_lgccLoad >= 1.0)
        {
            m_lgccLoad = 0.991;
        }
        if (m_lgccCalcLoad >= 1.0)
        {
            m_lgccCalcLoad = 0.991;
        }

        NS_LOG_INFO("ECN window: p_hat=" << m_lgccLoad << " calcLoad=" << m_lgccCalcLoad
                                         << " m=" << m << " ecnBytes=" << m_ackedBytesEcn
                                         << " totalBytes=" << m_ackedBytesTotal);

        UpdateAdaptiveGamma();
        UpdateLgccRate();

        // --- Per-RTT diagnostic row (senders only) ---
        if (s_diagStream && m_rateInitDone)
        {
            if (!m_flowIdAssigned)
            {
                m_flowId = s_flowCounter++;
                m_flowIdAssigned = true;
            }
            double rttMs = (m_minRtt < Time::Max()) ? m_minRtt.GetSeconds() * 1000.0 : 0.0;
            *s_diagStream << Simulator::Now().GetSeconds() << "," << m_flowId << "," << rttMs
                          << "," << m_lgccRate / 1e6 << "," << m_lgccCarryingCap / 1e6 << ","
                          << m_lgccLoad << "," << m_lgccCalcLoad << "," << m_gamma << ","
                          << latestTotal << "," << (m_lastAppGuardClamped ? 1 : 0) << ","
                          << (m_lastBackoffClamped ? 1 : 0);
            if (s_queueCol)
            {
                *s_diagStream << ",";
                s_queueCol(*s_diagStream);
            }
            *s_diagStream << "\n";
        }

        ResetWindow(tcb);
    }
}

void
TcpLgccLoop::ResetWindow(Ptr<TcpSocketState> tcb)
{
    m_nextSeq = tcb->m_nextTxSequence;
    m_ackedBytesEcn = 0;
    m_ackedBytesTotal = 0;
}

uint32_t
TcpLgccLoop::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    NS_LOG_FUNCTION(this << tcb << bytesInFlight);
    // Called on the classic-ECN CWR path (once per RTT containing ECE) and
    // on loss recovery.  ECN marks feed p_hat ONLY (OMNeT++ semantics): an
    // additional DCTCP-style cut here double-counts the marking signal --
    // at the dual equilibrium p* every window is marked, so a per-RTT
    // multiplicative cut makes the equilibrium unreachable and the system
    // parks below it in a limit cycle (EcnCwrResponse=true re-enables the
    // cut for A/B comparison).  Genuine loss is handled with a hard
    // halving in CongestionStateSet (CA_RECOVERY / CA_LOSS); with the
    // mark-don't-drop RED config loss only occurs on true buffer overflow.
    if (m_ecnCwrResponse && tcb->m_ecnState.Get() == TcpSocketState::ECN_ECE_RCVD)
    {
        double pNow = m_lgccLoad;
        if (m_ackedBytesTotal > 0)
        {
            pNow = std::max(pNow,
                            static_cast<double>(m_ackedBytesEcn) /
                                static_cast<double>(m_ackedBytesTotal));
        }
        pNow = std::min(pNow, 1.0);
        m_lgccRate = std::max(m_xMin, m_lgccRate * (1.0 - pNow / 2.0));
    }
    return std::max(2 * tcb->m_segmentSize, tcb->m_cWnd.Get() / 2);
}

void
TcpLgccLoop::CongestionStateSet(Ptr<TcpSocketState> tcb,
                                const TcpSocketState::TcpCongState_t newState)
{
    NS_LOG_FUNCTION(this << tcb << newState);
    if (newState == TcpSocketState::CA_RECOVERY || newState == TcpSocketState::CA_LOSS)
    {
        // Real packet loss (fast retransmit / RTO): hard multiplicative
        // brake.  ns-3-specific safety: pacing (not cwnd) is the operative
        // limiter here, so Reno's cwnd halving alone cannot slow the flow,
        // and without any brake a buffer-overflow ramp livelocks recovery.
        m_lgccRate = std::max(m_xMin, m_lgccRate * 0.5);
        NS_LOG_INFO("LGCC loss brake: x -> " << m_lgccRate);
    }
}

void
TcpLgccLoop::CeState0to1(Ptr<TcpSocketState> tcb)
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
TcpLgccLoop::CeState1to0(Ptr<TcpSocketState> tcb)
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
TcpLgccLoop::UpdateAckReserved(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event)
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
TcpLgccLoop::CwndEvent(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event)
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
