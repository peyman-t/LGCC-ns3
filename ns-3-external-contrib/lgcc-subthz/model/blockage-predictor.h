// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * blockage-predictor.h
 *
 * GRU-based blockage predictor for sub-THz links.
 * Architecture: Input(3) -> GRU(32) -> FC(1) -> Sigmoid
 *
 * Uses a heuristic model that mimics trained GRU behavior for simulation.
 */

#ifndef BLOCKAGE_PREDICTOR_H
#define BLOCKAGE_PREDICTOR_H

#include "sub-thz-channel.h"

#include "ns3/object.h"
#include "ns3/ptr.h"

#include <cmath>
#include <deque>
#include <string>
#include <vector>

namespace ns3 {

class BlockagePredictor : public Object
{
  public:
    static TypeId GetTypeId ();

    static constexpr int INPUT_DIM  = 3;
    static constexpr int HIDDEN_DIM = 32;
    static constexpr int WINDOW_LEN = 50;

    BlockagePredictor ();
    ~BlockagePredictor () override;

    void Initialize (bool useHeuristic = true, uint64_t seed = 42);
    void AddObservation (const BeamState& bs);

    /**
     * Load trained GRU weights from a text file (see scripts/train_predictor.py
     * export format). Normalisation is folded into the input weights, so raw
     * [rsrpNorm, angOffsetDeg, snrDeriv] observations are consumed directly.
     * Switches the predictor to GRU inference. Returns false on failure (the
     * caller then keeps whatever weights were already set).
     */
    bool LoadWeights (const std::string& path);

    /**
     * Predict P(LoS) at t+tau.
     * Returns value in [0, 1]: 1 = likely LoS, 0 = likely blocked.
     */
    double Predict () const;

    void SetThreshold (double t);
    double GetThreshold () const;
    int GetHistorySize () const;

    void SetSlopeMultiplier (double m);
    double GetSlopeMultiplier () const;

  private:
    static double Sigmoid (double x);
    static double Tanh (double x);

    // Heuristic predictor exploiting precursor signatures
    double HeuristicPredict () const;

    // Full GRU inference (for trained model weights)
    double GruInference () const;

    void InitRandomWeights (uint64_t seed);

    bool m_useHeuristic;
    double m_threshold;
    double m_slopeMultiplier;
    std::deque<std::vector<double>> m_history; // [rsrpNorm, angularOffset, dSnr]

    // GRU weights
    std::vector<std::vector<double>> m_Wz, m_Wr, m_Wh;
    std::vector<std::vector<double>> m_Uz, m_Ur, m_Uh;
    std::vector<double> m_bz, m_br, m_bh;
    std::vector<double> m_Wout;
    double m_bout;
    mutable std::vector<double> m_hidden;
};

} // namespace ns3

#endif // BLOCKAGE_PREDICTOR_H
