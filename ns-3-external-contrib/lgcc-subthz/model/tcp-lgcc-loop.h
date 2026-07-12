// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * TcpLgccLoop: paper-faithful LGCC sender for the honest multi-flow packet model.
 *
 * Same Algorithm 1 as TcpLgcc (tcp-lgcc.cc), but with two corrections that the
 * original packet port got wrong and that broke emergent multi-flow sharing:
 *
 *   1. x_init.  The paper sets x <- x_init "interpreted as the initial window
 *      size of TCP" (a few segments per RTT).  The original code initialised
 *      the rate at 0.5 * full link rate PER FLOW, so N flows started at
 *      0.5*N*C and saturated the bottleneck buffer instantly.  Here x_init is
 *      sized from the initial congestion window and the measured minRTT.
 *
 *   2. EWMA p-hat.  The paper smooths the loop marking probability:
 *      p_hat <- (1-alpha) p_hat + alpha * m   (m = ECN-marked ACK fraction).
 *      The original code fed the raw, noisy per-window fraction into the rate
 *      equation, so a single fully-marked window snapped the dual rate to the
 *      floor.  Here p_hat is EWMA-smoothed (AlphaEwma).
 *
 * Carrying capacity k = full link / predicted capacity (Eq. cc with k=c_l for
 * a single bottleneck loop), delivered via the static global setter -- NO k/N.
 * The per-flow fair share c_l/S emerges from the RED/ECN marking at the
 * bottleneck (Eq. dual2), exactly as in the paper's per-flow chaining.
 *
 * tcp-lgcc.{h,cc} is left untouched.
 */

#ifndef TCP_LGCC_LOOP_H
#define TCP_LGCC_LOOP_H

#include "ns3/data-rate.h"
#include "ns3/tcp-congestion-ops.h"
#include "ns3/tcp-socket-state.h"
#include "ns3/traced-callback.h"

#include <functional>
#include <ostream>
#include <string>

namespace ns3
{

/**
 * @ingroup congestionOps
 * @brief Paper-faithful LGCC sender (Algorithm 1) for honest multi-flow.
 */
class TcpLgccLoop : public TcpCongestionOps
{
  public:
    static TypeId GetTypeId();

    TcpLgccLoop();
    TcpLgccLoop(const TcpLgccLoop& sock);
    ~TcpLgccLoop() override;

    /** Global carrying capacity k = link/predicted capacity (bps); 0 disables. */
    static void SetGlobalCarryingCapacity(double capBps);
    static double GetGlobalCarryingCapacity();

    /**
     * Per-RTT diagnostic logging.  When a stream is set, every sender logs one
     * CSV row at each rate update (per ACK-flight): time, flow, minrtt, rate,
     * k, p_hat, calcLoad, gamma, then the queue columns written by the queue
     * writer (queue occupancy + RED marking probability).
     */
    static void SetDiagStream(std::ostream* os);
    static void SetQueueColumnWriter(std::function<void(std::ostream&)> fn);

    std::string GetName() const override;
    void Init(Ptr<TcpSocketState> tcb) override;

    bool HasCongControl() const override;
    void CongControl(Ptr<TcpSocketState> tcb,
                     const TcpRateOps::TcpRateConnection& rc,
                     const TcpRateOps::TcpRateSample& rs) override;

    uint32_t GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight) override;
    void PktsAcked(Ptr<TcpSocketState> tcb, uint32_t segmentsAcked, const Time& rtt) override;
    void CwndEvent(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event) override;
    void CongestionStateSet(Ptr<TcpSocketState> tcb,
                            const TcpSocketState::TcpCongState_t newState) override;

    Ptr<TcpCongestionOps> Fork() override;

    /** Current LGCC send rate x (bps) — read by LgccRelayApp for rwnd feedback. */
    double GetLgccRate() const
    {
        return m_lgccRate;
    }

    /** Minimum RTT observed by this sender (Time::Max() until measured). */
    Time GetLgccMinRtt() const
    {
        return m_minRtt;
    }

  private:
    // --- LGCC rate state ---
    double m_lgccRate;        //!< Current send rate x (bps)
    double m_lgccCarryingCap; //!< Carrying capacity k (bps)
    double m_lgccLoad;        //!< EWMA-smoothed marking probability p_hat (rate eq)
    double m_lgccCalcLoad;    //!< Sliding-window ECN fraction (for adaptive gamma)

    // --- Adaptive step size ---
    double m_gamma;
    double m_gammaInit;
    double m_gammaConv;

    // --- LG parameters ---
    double m_phi1;
    double m_phi2;
    bool m_adaptiveGamma; //!< OMNeT++ lgccAdaptiveR; false = fixed gamma=GammaInit
    double m_alphaEwma;   //!< EWMA smoothing for p_hat (paper alpha); 0 = raw

    // --- Rate thresholds / init ---
    double m_linkRateBps; //!< Configured link rate (k clamp)
    double m_xMin;        //!< Minimum rate
    uint32_t m_initCwnd;  //!< Initial window in segments (paper x_init basis)
    double m_initRateBps; //!< Optional explicit x_init (bps); 0 = derive from initCwnd
    bool m_rateInitDone;  //!< Whether x_init was sized from a measured minRTT

    // --- ECN tracking (DCTCP-style) ---
    uint32_t m_ackedBytesEcn;
    uint32_t m_ackedBytesTotal;
    SequenceNumber32 m_nextSeq;
    bool m_nextSeqFlag;
    bool m_ceState;
    bool m_delayedAckReserved;
    SequenceNumber32 m_priorRcvNxt;
    bool m_priorRcvNxtFlag;

    // --- Sliding ECN window (OMNeT++ lgcc_winSize = 40) ---
    static const int LGCC_WIN_SIZE = 40;
    double m_ecnWinMarked[LGCC_WIN_SIZE] = {};
    double m_ecnWinTotal[LGCC_WIN_SIZE] = {};

    // --- Slow-start counter ---
    uint32_t m_lgccCntr;
    bool m_firstEcnSeen;

    // --- Pacing ---
    bool m_usePacing;

    // --- MinRTT tracking ---
    Time m_minRtt;
    bool m_minRttExpired;

    // --- Per-minRTT rate-update gating (OMNeT++ dctcp_lastCalcTime) ---
    Time m_lastCalcTime; //!< Time of last rate update; next update >= minRtt later

    // --- Rate method ---
    std::string m_method;

    // --- Sudden-drop threshold (Method=PrimalDual) ---
    // A per-ACK carrying-capacity decrease counts as "sudden" (dual snap) when
    // newCap < m_dropThresh * prevCap; milder decreases are left to the primal
    // controller.  Other methods snap on any decrease (OMNeT++ behavior).
    double m_dropThresh;

    // --- In-band carrying capacity (OMNeT++ recvCarryingCap = snd_wnd * 8) ---
    bool m_useRwndCap;

    // --- Optional DCTCP-style CWR cut (off: marks feed p_hat only) ---
    bool m_ecnCwrResponse;

    // --- App-limited guard (relay loops) ---
    bool m_appLimitedGuard;    //!< Don't grow rate in app-limited windows
    double m_windowActualBps;  //!< Delivered throughput of the last gated window
    bool m_lastAppGuardClamped; //!< Diagnostic: app guard changed the last update

    // --- Adaptive gamma thresholds ---
    double m_nearThresh;

    // --- Per-update backoff bound (packet-level tuning, NOT in OMNeT++) ---
    // A single high-p_hat window must not collapse the rate to x_min; bound the
    // per-update decrease to m_maxBackoff * previous rate.  Bypassed on a
    // carrying-capacity drop (blockage) so that path stays fast.  0 = disabled.
    double m_maxBackoff;
    bool m_lastBackoffClamped; //!< Diagnostic: backoff floor changed the last update

    // --- Helpers ---
    void RefreshCarryingCap(Ptr<TcpSocketState> tcb);
    void UpdateLgccRate();
    void UpdateAdaptiveGamma();
    double ComputeDualEstimate() const;
    double ComputeDualEstimateSmoothed() const;

    void CeState0to1(Ptr<TcpSocketState> tcb);
    void CeState1to0(Ptr<TcpSocketState> tcb);
    void UpdateAckReserved(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event);
    void ResetWindow(Ptr<TcpSocketState> tcb);

    TracedCallback<double, double, double> m_traceRateUpdate;

    static double s_globalCarryingCap;

    // --- Per-RTT diagnostic logging ---
    uint32_t m_flowId;        //!< Logical flow id (assigned at first update)
    bool m_flowIdAssigned;    //!< Whether m_flowId is set
    static std::ostream* s_diagStream;
    static std::function<void(std::ostream&)> s_queueCol;
    static uint32_t s_flowCounter;
};

} // namespace ns3

#endif // TCP_LGCC_LOOP_H
