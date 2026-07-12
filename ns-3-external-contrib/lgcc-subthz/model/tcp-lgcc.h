// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/*
 * LGCC Congestion Control for ns-3 (packet-level)
 *
 * Implements the Logistic Growth Congestion Control (LGCC) algorithm
 * as a TcpCongestionOps subclass. Based on the OMNeT++ reference
 * implementation (LGCC2.cc) and the original LGCC paper.
 *
 * LGCC is a rate-based CC that uses ECN feedback (DCTCP-style) to
 * drive a logistic growth rate equation. It uses pacing (BBR-style)
 * rather than cwnd-based sending.
 */

#ifndef TCP_LGCC_H
#define TCP_LGCC_H

#include "ns3/data-rate.h"
#include "ns3/tcp-congestion-ops.h"
#include "ns3/tcp-socket-state.h"
#include "ns3/traced-callback.h"

#include <string>

namespace ns3
{

/**
 * @ingroup congestionOps
 * @brief LGCC congestion control algorithm (packet-level)
 *
 * Rate-based congestion control using logistic growth with ECN feedback.
 * Combines DCTCP-style ECN measurement with BBR-style pacing.
 */
class TcpLgcc : public TcpCongestionOps
{
  public:
    static TypeId GetTypeId();

    TcpLgcc();
    TcpLgcc(const TcpLgcc& sock);
    ~TcpLgcc() override;

    /**
     * Set a global carrying capacity that all TcpLgcc instances will
     * read on every rate update. Pass 0 to disable (use per-socket value).
     */
    static void SetGlobalCarryingCapacity(double capBps);
    static double GetGlobalCarryingCapacity();

    std::string GetName() const override;
    void Init(Ptr<TcpSocketState> tcb) override;

    // Rate-based: use CongControl instead of IncreaseWindow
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

  private:
    // --- LGCC rate state (from LGCC2.cc) ---
    double m_lgccRate;        //!< Current send rate x (bps)
    double m_lgccCarryingCap; //!< Carrying capacity k (bps)
    double m_lgccLoad;        //!< Per-window ECN fraction p̂ (for rate eq)
    double m_lgccCalcLoad;    //!< Sliding-window smoothed ECN fraction (for adaptive γ)

    // --- Adaptive step size (Algorithm 1) ---
    double m_gamma;     //!< Current step size γ (r in LGCC2.cc)
    double m_gammaInit; //!< Initial (aggressive) γ  (lgcc2_rInit)
    double m_gammaConv; //!< Converged (conservative) γ (lgcc2_rConv)

    // --- LG parameters ---
    double m_phi1;      //!< LGC base φ₁
    double m_phi2;      //!< Deflation base φ₂
    double m_alphaEwma; //!< EWMA smoothing for ECN fraction (0=raw)

    // --- Rate thresholds ---
    double m_linkRateBps; //!< Configured link rate
    double m_xMin;        //!< Minimum rate

    // --- ECN tracking (DCTCP-style) ---
    uint32_t m_ackedBytesEcn;       //!< ECN-marked acked bytes in window
    uint32_t m_ackedBytesTotal;     //!< Total acked bytes in window
    SequenceNumber32 m_nextSeq;     //!< End of current observation window
    bool m_nextSeqFlag;             //!< Whether m_nextSeq has been initialized
    bool m_ceState;                 //!< Current CE state
    bool m_delayedAckReserved;      //!< Delayed ACK state
    SequenceNumber32 m_priorRcvNxt; //!< Prior RcvNxt for DCTCP ACK generation
    bool m_priorRcvNxtFlag;         //!< Whether m_priorRcvNxt initialized

    // --- Sliding ECN window (LGCC2.cc ecnmarked[]/total[]) ---
    static const int LGCC_WIN_SIZE = 4;         //!< Sliding window size
    double m_ecnWinMarked[LGCC_WIN_SIZE] = {};  //!< ECN marked per window
    double m_ecnWinTotal[LGCC_WIN_SIZE] = {};   //!< Total acked per window

    // --- Slow-start counter (LGCC2.cc lgcc_cntr) ---
    uint32_t m_lgccCntr;  //!< Counter; first 5 windows use rInit
    bool m_firstEcnSeen;  //!< Set true after first ECN mark (lgcc_fnem)

    // --- Pacing ---
    bool m_usePacing; //!< Whether to use pacing (LGCC2 = true)

    // --- MinRTT tracking ---
    Time m_minRtt;        //!< Minimum RTT observed
    bool m_minRttExpired; //!< Whether to reset minRtt

    // --- Rate method ---
    std::string m_method; //!< "Primal", "Dual1", or "Dual2" (LGCC2.cc lgcc_method)

    // --- Adaptive γ thresholds (0.015 * k in LGCC2.cc) ---
    double m_nearThresh; //!< Near-convergence fraction of k (default 0.015)

    // --- Helpers ---
    void UpdateLgccRate();
    void UpdateAdaptiveGamma();
    double ComputeDualEstimate() const;
    double ComputeDualEstimateSmoothed() const;

    void CeState0to1(Ptr<TcpSocketState> tcb);
    void CeState1to0(Ptr<TcpSocketState> tcb);
    void UpdateAckReserved(Ptr<TcpSocketState> tcb, const TcpSocketState::TcpCAEvent_t event);
    void ResetWindow(Ptr<TcpSocketState> tcb);

    // --- Traced callbacks ---
    TracedCallback<double, double, double> m_traceRateUpdate;

    // --- Global carrying capacity (set externally by channel updates) ---
    static double s_globalCarryingCap;
};

} // namespace ns3

#endif // TCP_LGCC_H
