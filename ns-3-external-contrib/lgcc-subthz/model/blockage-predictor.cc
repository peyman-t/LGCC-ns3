// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * blockage-predictor.cc
 *
 * GRU blockage predictor implementation.
 */

#include "blockage-predictor.h"

#include "ns3/log.h"

#include <fstream>
#include <random>
#include <sstream>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("BlockagePredictor");
NS_OBJECT_ENSURE_REGISTERED(BlockagePredictor);

TypeId
BlockagePredictor::GetTypeId()
{
    static TypeId tid = TypeId("ns3::BlockagePredictor")
                            .SetParent<Object>()
                            .SetGroupName("LgccSubthz")
                            .AddConstructor<BlockagePredictor>();
    return tid;
}

BlockagePredictor::BlockagePredictor()
    : m_useHeuristic(true),
      m_threshold(0.5),
      m_slopeMultiplier(1500.0),
      m_bout(0)
{
    m_hidden.resize(HIDDEN_DIM, 0.0);
}

BlockagePredictor::~BlockagePredictor()
{
}

void
BlockagePredictor::Initialize(bool useHeuristic, uint64_t seed)
{
    m_useHeuristic = useHeuristic;
    m_hidden.assign(HIDDEN_DIM, 0.0);
    m_history.clear();
    if (!useHeuristic)
    {
        InitRandomWeights(seed);
    }
}

void
BlockagePredictor::InitRandomWeights(uint64_t seed)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> dist(0, 0.1);

    auto makeMat = [&](int rows, int cols) {
        std::vector<std::vector<double>> m(rows, std::vector<double>(cols));
        for (auto& row : m)
        {
            for (auto& v : row)
            {
                v = dist(rng);
            }
        }
        return m;
    };
    auto makeVec = [&](int n) {
        std::vector<double> v(n);
        for (auto& x : v)
        {
            x = dist(rng);
        }
        return v;
    };

    m_Wz = makeMat(HIDDEN_DIM, INPUT_DIM);
    m_Wr = makeMat(HIDDEN_DIM, INPUT_DIM);
    m_Wh = makeMat(HIDDEN_DIM, INPUT_DIM);
    m_Uz = makeMat(HIDDEN_DIM, HIDDEN_DIM);
    m_Ur = makeMat(HIDDEN_DIM, HIDDEN_DIM);
    m_Uh = makeMat(HIDDEN_DIM, HIDDEN_DIM);
    m_bz = makeVec(HIDDEN_DIM);
    m_br = makeVec(HIDDEN_DIM);
    m_bh = makeVec(HIDDEN_DIM);
    m_Wout = makeVec(HIDDEN_DIM);
    m_bout = dist(rng);
}

void
BlockagePredictor::AddObservation(const BeamState& bs)
{
    m_history.push_back({bs.rsrpNorm, bs.angularOffsetDeg, bs.snrDerivative});
    if (static_cast<int>(m_history.size()) > WINDOW_LEN)
    {
        m_history.pop_front();
    }
}

double
BlockagePredictor::Predict() const
{
    if (m_useHeuristic)
    {
        return HeuristicPredict();
    }
    return GruInference();
}

bool
BlockagePredictor::LoadWeights(const std::string& path)
{
    std::ifstream in(path);
    if (!in.is_open())
    {
        NS_LOG_WARN("BlockagePredictor: cannot open weights file '" << path
                    << "'; keeping existing weights");
        return false;
    }

    auto readMat = [](std::istringstream& ss,
                      std::vector<std::vector<double>>& M,
                      int rows,
                      int cols) -> bool {
        M.assign(rows, std::vector<double>(cols, 0.0));
        for (int i = 0; i < rows; i++)
        {
            for (int j = 0; j < cols; j++)
            {
                if (!(ss >> M[i][j]))
                {
                    return false;
                }
            }
        }
        return true;
    };
    auto readVec = [](std::istringstream& ss, std::vector<double>& v, int n) -> bool {
        v.assign(n, 0.0);
        for (int i = 0; i < n; i++)
        {
            if (!(ss >> v[i]))
            {
                return false;
            }
        }
        return true;
    };

    int parsed = 0;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::istringstream ss(line);
        std::string key;
        ss >> key;
        if (key == "INPUT_DIM" || key == "HIDDEN_DIM")
        {
            int v = 0;
            ss >> v;
            if ((key == "INPUT_DIM" && v != INPUT_DIM) ||
                (key == "HIDDEN_DIM" && v != HIDDEN_DIM))
            {
                NS_LOG_WARN("BlockagePredictor: weights dimension mismatch in " << path);
                return false;
            }
            continue;
        }
        bool ok = true;
        if (key == "Wz")        ok = readMat(ss, m_Wz, HIDDEN_DIM, INPUT_DIM);
        else if (key == "Wr")   ok = readMat(ss, m_Wr, HIDDEN_DIM, INPUT_DIM);
        else if (key == "Wh")   ok = readMat(ss, m_Wh, HIDDEN_DIM, INPUT_DIM);
        else if (key == "Uz")   ok = readMat(ss, m_Uz, HIDDEN_DIM, HIDDEN_DIM);
        else if (key == "Ur")   ok = readMat(ss, m_Ur, HIDDEN_DIM, HIDDEN_DIM);
        else if (key == "Uh")   ok = readMat(ss, m_Uh, HIDDEN_DIM, HIDDEN_DIM);
        else if (key == "bz")   ok = readVec(ss, m_bz, HIDDEN_DIM);
        else if (key == "br")   ok = readVec(ss, m_br, HIDDEN_DIM);
        else if (key == "bh")   ok = readVec(ss, m_bh, HIDDEN_DIM);
        else if (key == "Wout") ok = readVec(ss, m_Wout, HIDDEN_DIM);
        else if (key == "bout")
        {
            std::vector<double> tmp;
            ok = readVec(ss, tmp, 1);
            if (ok)
            {
                m_bout = tmp[0];
            }
        }
        else
        {
            continue; // unknown key
        }
        if (!ok)
        {
            NS_LOG_WARN("BlockagePredictor: malformed tensor '" << key << "' in " << path);
            return false;
        }
        parsed++;
    }

    if (parsed != 11)
    {
        NS_LOG_WARN("BlockagePredictor: expected 11 tensors, parsed " << parsed
                    << " in " << path);
        return false;
    }

    m_useHeuristic = false;
    m_hidden.assign(HIDDEN_DIM, 0.0);
    NS_LOG_INFO("BlockagePredictor: loaded trained GRU weights from " << path);
    return true;
}

void
BlockagePredictor::SetThreshold(double t)
{
    m_threshold = t;
}

double
BlockagePredictor::GetThreshold() const
{
    return m_threshold;
}

int
BlockagePredictor::GetHistorySize() const
{
    return static_cast<int>(m_history.size());
}

void
BlockagePredictor::SetSlopeMultiplier(double m)
{
    m_slopeMultiplier = m;
}

double
BlockagePredictor::GetSlopeMultiplier() const
{
    return m_slopeMultiplier;
}

double
BlockagePredictor::Sigmoid(double x)
{
    x = std::max(-20.0, std::min(20.0, x));
    return 1.0 / (1.0 + std::exp(-x));
}

double
BlockagePredictor::Tanh(double x)
{
    x = std::max(-20.0, std::min(20.0, x));
    return std::tanh(x);
}

double
BlockagePredictor::HeuristicPredict() const
{
    int n = static_cast<int>(m_history.size());
    if (n < 5)
    {
        return 1.0; // Not enough data, assume LoS
    }

    // ---- Primary signal: RSRP slope via linear regression ----
    // Least-squares fit of rsrpNorm over the window gives a robust
    // per-step slope that is insensitive to individual-sample noise.
    double sumT = 0, sumR = 0;
    for (int i = 0; i < n; i++)
    {
        sumT += i;
        sumR += m_history[i][0]; // rsrpNorm
    }
    double meanT = sumT / n;
    double meanR = sumR / n;
    double num = 0, den = 0;
    for (int i = 0; i < n; i++)
    {
        double dT = i - meanT;
        num += dT * (m_history[i][0] - meanR);
        den += dT * dT;
    }
    double rsrpSlope = (den > 1e-12) ? num / den : 0.0;

    // ---- Secondary signal: angular jitter increase ----
    int half = std::max(1, n / 2);
    double jitterRecent = 0, jitterOlder = 0;
    for (int i = n - half; i < n; i++)
    {
        jitterRecent += std::abs(m_history[i][1]);
    }
    for (int i = 0; i < half; i++)
    {
        jitterOlder += std::abs(m_history[i][1]);
    }
    jitterRecent /= half;
    jitterOlder /= half;

    double currentRsrp = m_history.back()[0];

    // Score: baseline = 3.0 (strongly LoS).
    // A 25 dB precursor ramp over 10 ms = 100 steps gives rsrpSlope ~ -0.0031/step.
    // Multiplier 1500 (frozen after Batch A S1 sweep; was 3000) maps that to
    // score-4.7, driving pLos below 0.7.  Lower multiplier eliminates
    // false-alarm dips during LoS while still detecting real precursors.
    double score = 3.0;

    // RSRP slope (negative = declining beam quality)
    if (rsrpSlope < 0)
    {
        score += rsrpSlope * m_slopeMultiplier;
    }

    // Angular jitter increase (secondary/confirming signal)
    if (jitterRecent > jitterOlder * 1.5 && jitterRecent > 0.3)
    {
        score -= 1.0;
    }

    // Very low RSRP (already in or near blockage)
    if (currentRsrp < 0.25)
    {
        score -= 3.0;
    }
    else if (currentRsrp < 0.4)
    {
        score -= 1.0;
    }

    return Sigmoid(score);
}

double
BlockagePredictor::GruInference() const
{
    std::vector<double> h(HIDDEN_DIM, 0.0);

    for (const auto& x : m_history)
    {
        std::vector<double> z(HIDDEN_DIM), r(HIDDEN_DIM), hCand(HIDDEN_DIM);

        // z = sigmoid(W_z * x + U_z * h + b_z)
        for (int j = 0; j < HIDDEN_DIM; j++)
        {
            double val = m_bz[j];
            for (int k = 0; k < INPUT_DIM; k++)
            {
                val += m_Wz[j][k] * x[k];
            }
            for (int k = 0; k < HIDDEN_DIM; k++)
            {
                val += m_Uz[j][k] * h[k];
            }
            z[j] = Sigmoid(val);
        }

        // r = sigmoid(W_r * x + U_r * h + b_r)
        for (int j = 0; j < HIDDEN_DIM; j++)
        {
            double val = m_br[j];
            for (int k = 0; k < INPUT_DIM; k++)
            {
                val += m_Wr[j][k] * x[k];
            }
            for (int k = 0; k < HIDDEN_DIM; k++)
            {
                val += m_Ur[j][k] * h[k];
            }
            r[j] = Sigmoid(val);
        }

        // h_cand = tanh(W_h * x + U_h * (r . h) + b_h)
        for (int j = 0; j < HIDDEN_DIM; j++)
        {
            double val = m_bh[j];
            for (int k = 0; k < INPUT_DIM; k++)
            {
                val += m_Wh[j][k] * x[k];
            }
            for (int k = 0; k < HIDDEN_DIM; k++)
            {
                val += m_Uh[j][k] * (r[k] * h[k]);
            }
            hCand[j] = Tanh(val);
        }

        // h = (1-z) . h + z . h_cand
        for (int j = 0; j < HIDDEN_DIM; j++)
        {
            h[j] = (1.0 - z[j]) * h[j] + z[j] * hCand[j];
        }
    }

    m_hidden = h;

    // Output: sigmoid(W_out . h + b_out)
    double logit = m_bout;
    for (int j = 0; j < HIDDEN_DIM; j++)
    {
        logit += m_Wout[j] * h[j];
    }
    return Sigmoid(logit);
}

} // namespace ns3
