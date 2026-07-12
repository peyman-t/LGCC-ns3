// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-experiment-runner.cc
 *
 * Experiment runner for paper scenarios S1--S6 (Section V).
 *
 * Scenarios:
 *   S1. Single-flow abrupt blockage over 140-GHz hotspot link
 *   S2. Multi-flow fairness under IC hotspot traffic
 *   S3. Prediction-horizon and forecast-quality ablation
 *   S4. Two-hop chain with 140-GHz relay and 220-GHz access
 *   S5. HRLLC industrial cell with background eMBB
 *   S6. ISAC/AIAC-assisted prediction comparison
 *
 * Usage:
 *   ./ns3 run "lgcc-experiment-runner --scenario=0"    (all)
 *   ./ns3 run "lgcc-experiment-runner --scenario=1"    (S1 only)
 */

#include "ns3/core-module.h"
#include "ns3/lgcc-router.h"
#include "ns3/lgcc-subthz-helper.h"

#include <sys/stat.h>

using namespace ns3;

// Path to the trained GRU weights used by the S6 "learned" predictor mode.
// Overridable via --gruWeights so a horizon sweep can compare weight files.
static std::string g_gruWeights = "../ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt";

static void
EnsureDir (const std::string& dir)
{
    mkdir (dir.c_str (), 0755);
}

void
RunScenarioS1 (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Scenario S1: Single-flow abrupt blockage, 140-GHz hotspot <<<\n";
    // Paper: Nominal 20 Gb/s, blockage at t={5,10,15}s, each 10 ms,
    // 20->2 Gb/s with 0.25 ms linear ramps. One greedy flow. Duration 20 s.
    LgccSubthzHelper helper;

    for (int s = 0; s < numSeeds; s++)
    {
        uint64_t seed = baseSeed + s;
        LgccSimConfig cfg;
        cfg.topology = "single";
        cfg.freqGhz = 140.0;
        cfg.numFlows = 1;
        cfg.durationS = 20.0;
        cfg.tauMs = 1.0;
        cfg.useRis = true;
        cfg.seed = seed;
        cfg.outputDir = outDir;
        cfg.deterministicBlockage = true;
        cfg.blockageTimes = {5.0, 10.0, 15.0};
        cfg.blockageDurationS = 0.010;
        cfg.blockageRampS = 0.00025;
        cfg.blockedRateFraction = 0.1;  // 20 -> 2 Gb/s = 10%

        auto results = helper.RunAllAlgorithms(cfg);
        for (auto& m : results)
        {
            m.SaveToCsv(outDir + "/" + m.algorithmName + "_S1_seed" + std::to_string(seed) + ".csv");
        }
        if (s == 0)
        {
            LgccSubthzHelper::PrintSummaryTable(results);
            LgccSubthzHelper::SaveLatexTable(results, outDir + "/table_S1.tex");
        }
    }
}

void
RunScenarioS2 (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Scenario S2: Multi-flow fairness under IC hotspot traffic <<<\n";
    // Paper: Same topology as S1, 8 greedy flows at t=0,0.5,...,3.5s.
    // Service: Markov {20,10,2} Gbps, mean holding {150,40,15} ms.
    LgccSubthzHelper helper;

    for (int s = 0; s < numSeeds; s++)
    {
        uint64_t seed = baseSeed + s;
        LgccSimConfig cfg;
        cfg.topology = "single";
        cfg.freqGhz = 140.0;
        cfg.numFlows = 8;
        cfg.durationS = 20.0;
        cfg.tauMs = 1.0;
        cfg.lambdaB = 1.0;
        cfg.useRis = true;
        cfg.seed = seed;
        cfg.outputDir = outDir;

        // Run all 5 baselines (paper Section V baselines)
        auto results = helper.RunAllAlgorithms(cfg);
        for (auto& m : results)
        {
            m.SaveToCsv(outDir + "/" + m.algorithmName + "_S2_seed" + std::to_string(seed) + ".csv");
        }
        if (s == 0)
        {
            LgccSubthzHelper::PrintSummaryTable(results);
            LgccSubthzHelper::SaveLatexTable(results, outDir + "/table_S2.tex");
        }
    }
}

void
RunScenarioS3 (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Scenario S3: Prediction-horizon and forecast-quality ablation <<<\n";
    // Paper: S1 topology, τ ∈ {0, 0.5, 1, 2, 5} ms.
    LgccSubthzHelper helper;

    std::ofstream summary(outDir + "/S3_tau_sweep.csv");
    summary << "tau_ms,seed,throughput_bps,utilization_pct,delay_p50_s,delay_p99_s,"
               "max_qdelay_s,qdelay_p999_s,recovery_s\n";

    for (double tau : {0.0, 0.5, 1.0, 2.0, 3.0, 4.0, 5.0})
    {
        for (int s = 0; s < numSeeds; s++)
        {
            uint64_t seed = baseSeed + s;
            LgccSimConfig cfg;
            cfg.topology = "single";
            cfg.freqGhz = 140.0;
            cfg.numFlows = 1;
            cfg.durationS = 20.0;
            cfg.tauMs = tau;
            cfg.useRis = true;
            cfg.seed = seed;
            cfg.outputDir = outDir;
            cfg.deterministicBlockage = true;
            cfg.blockageTimes = {5.0, 10.0, 15.0};
            cfg.blockageDurationS = 0.010;
            cfg.blockageRampS = 0.00025;
            cfg.blockedRateFraction = 0.1;

            Simulator::Destroy();

            auto m = helper.RunFluidSimulation(cfg, 0); // LGCC-P only
            summary << tau << "," << seed << "," << m.avgThroughput << ","
                    << m.utilization << "," << m.delayP50 << "," << m.delayP99 << ","
                    << m.maxQueueDelay << "," << m.qDelayP999 << ","
                    << m.avgRecoveryTimeS << "\n";

            if (s == 0)
            {
                std::cout << "  τ=" << tau << " ms: Throughput=" << std::fixed
                          << std::setprecision(1) << m.avgThroughput / 1e9
                          << " Gbps, maxQDelay=" << m.maxQueueDelay * 1000
                          << " ms, recovery=" << m.avgRecoveryTimeS * 1000 << " ms\n";
                m.SaveToCsv(outDir + "/LGCC-P_S3_tau_" + std::to_string((int)(tau * 10))
                            + "tenths_ms.csv");
            }
        }
    }
}

void
RunScenarioS4 (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Scenario S4: Two-hop chain 140-GHz relay + 220-GHz access <<<\n";
    // Paper: hop 1 = 25 Gb/s (140 GHz), hop 2 = 15 Gb/s (220 GHz).
    // Blockage: each hop switches between nominal and 10% of nominal.
    // Mean blockage duration 8 ms on hop 1, 12 ms on hop 2.
    LgccSubthzHelper helper;

    for (int s = 0; s < numSeeds; s++)
    {
        uint64_t seed = baseSeed + s;
        LgccSimConfig cfg;
        cfg.topology = "multihop"; // wired -> 140-GHz relay -> 220-GHz access
        cfg.freqGhz = 140.0; // first wireless hop
        cfg.numFlows = 1;
        cfg.durationS = 20.0;
        cfg.tauMs = 1.0;
        cfg.lambdaB = 1.0;
        cfg.useRis = true;
        cfg.seed = seed;
        cfg.outputDir = outDir;

        auto results = helper.RunAllAlgorithms(cfg);
        for (auto& m : results)
        {
            m.SaveToCsv(outDir + "/" + m.algorithmName + "_S4_seed" + std::to_string(seed) + ".csv");
        }
        if (s == 0)
        {
            LgccSubthzHelper::PrintSummaryTable(results);
            LgccSubthzHelper::SaveLatexTable(results, outDir + "/table_S4.tex");
        }
    }
}

void
RunScenarioS5 (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Scenario S5: HRLLC industrial cell with background eMBB <<<\n";
    // Paper: 140 GHz, nominal 10 Gb/s, periodic obstruction every 100 ms
    // lasting 5 ms, drops to 1 Gb/s. 1 control flow + 3 greedy eMBB flows.
    LgccSubthzHelper helper;

    for (int s = 0; s < numSeeds; s++)
    {
        uint64_t seed = baseSeed + s;
        LgccSimConfig cfg;
        cfg.topology = "single";
        cfg.freqGhz = 140.0;
        cfg.numFlows = 4; // 1 control + 3 eMBB
        cfg.durationS = 20.0;
        cfg.tauMs = 1.0;
        cfg.lambdaB = 10.0; // ~every 100 ms
        cfg.useRis = true;
        cfg.seed = seed;
        cfg.outputDir = outDir;
        // Use deterministic periodic blockage
        cfg.deterministicBlockage = true;
        cfg.blockageDurationS = 0.005; // 5 ms
        cfg.blockageRampS = 0.00025;
        cfg.blockedRateFraction = 0.1; // 10 -> 1 Gb/s = 10%
        // Generate periodic blockage every 100 ms for 20 s
        for (double t = 0.1; t < 20.0; t += 0.1)
        {
            cfg.blockageTimes.push_back(t);
        }

        auto results = helper.RunAllAlgorithms(cfg);
        for (auto& m : results)
        {
            m.SaveToCsv(outDir + "/" + m.algorithmName + "_S5_seed" + std::to_string(seed) + ".csv");
        }
        if (s == 0)
        {
            LgccSubthzHelper::PrintSummaryTable(results);
            LgccSubthzHelper::SaveLatexTable(results, outDir + "/table_S5.tex");
        }
    }
}

void
RunScenarioS6 (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Scenario S6: ISAC/AIAC-assisted prediction comparison <<<\n";
    // Paper: S4 topology. Predictor modes: reactive, learned (GRU), sensing (heuristic), oracle.
    LgccSubthzHelper helper;

    std::ofstream summary(outDir + "/S6_predictor_comparison.csv");
    summary << "mode,seed,throughput_bps,utilization_pct,delay_p50_s,delay_p99_s,"
               "max_qdelay_s,qdelay_p999_s,recovery_s\n";

    // Each mode now has a genuinely distinct code path:
    //  - reactive:  algId=1 (LGCC_REACTIVE), τ=0, no predictor
    //  - learned:   algId=0 (LGCC_PREDICTIVE), τ=1ms, GRU predictor (useHeuristic=false)
    //  - sensing:   algId=0 (LGCC_PREDICTIVE), τ=2ms, heuristic predictor (useHeuristic=true)
    //  - oracle:    algId=2 (ORACLE), τ=2ms, perfect future knowledge
    struct PredMode { std::string name; uint8_t algId; double tauMs; bool heuristic; };
    std::vector<PredMode> modes = {
        {"reactive",  1, 0.0, true},   // LGCC-R (τ=0)
        {"learned",   0, 1.0, false},  // LGCC-P + GRU predictor
        {"sensing",   0, 2.0, true},   // LGCC-P + heuristic/sensing predictor
        {"oracle",    2, 2.0, true},   // Oracle: perfect future blockage knowledge
    };

    for (auto& mode : modes)
    {
        for (int s = 0; s < numSeeds; s++)
        {
            uint64_t seed = baseSeed + s;
            LgccSimConfig cfg;
            cfg.topology = "twohop";
            cfg.freqGhz = 140.0;
            cfg.numFlows = 1;
            cfg.durationS = 20.0;
            cfg.tauMs = mode.tauMs;
            cfg.predictorHeuristic = mode.heuristic;
            cfg.gruWeightsPath = g_gruWeights;
            cfg.lambdaB = 1.0;
            cfg.useRis = true;
            cfg.seed = seed;
            cfg.outputDir = outDir;

            Simulator::Destroy();

            std::cout << "  [S6] mode=" << mode.name
                      << " predictor=" << (mode.algId == 1 ? "none"
                                          : mode.algId == 2 ? "oracle"
                                          : mode.heuristic ? "heuristic" : "GRU")
                      << " tau=" << mode.tauMs << "ms seed=" << seed << "\n";

            auto m = helper.RunFluidSimulation(cfg, mode.algId);
            summary << mode.name << "," << seed << "," << m.avgThroughput << ","
                    << m.utilization << "," << m.delayP50 << "," << m.delayP99 << ","
                    << m.maxQueueDelay << "," << m.qDelayP999 << ","
                    << m.avgRecoveryTimeS << "\n";

            // Save the per-seed time series for every seed so that Fig.~8 can be
            // averaged across seeds (not just the representative seed).
            m.SaveToCsv(outDir + "/" + mode.name + "_S6_seed" + std::to_string(seed) + ".csv");
            if (s == 0)
            {
                std::cout << "  " << mode.name << ": Throughput=" << std::fixed
                          << std::setprecision(1) << m.avgThroughput / 1e9
                          << " Gbps, maxQDelay=" << m.maxQueueDelay * 1000
                          << " ms, recovery=" << m.avgRecoveryTimeS * 1000 << " ms\n";
                m.SaveToCsv(outDir + "/" + mode.name + "_S6.csv");
            }
        }
    }
}

// ============================================================
//  Batch A: S1 predictor robustness sweep
// ============================================================
void
RunBatchA (const std::string& outDir, uint64_t baseSeed, int numSeeds)
{
    std::cout << "\n>>> Batch A: S1 predictor robustness sweep <<<\n";

    struct Variant {
        std::string name;
        double slopeMultiplier;
        double persistenceFilterMs;
    };

    std::vector<Variant> variants = {
        {"baseline",       3000.0,  0.0},
        {"slope1500",      1500.0,  0.0},
        {"slope1500_pf2",  1500.0,  2.0},
    };

    LgccSubthzHelper helper;

    for (auto& v : variants)
    {
        std::cout << "  [BatchA] variant=" << v.name
                  << " slopeMult=" << v.slopeMultiplier
                  << " persistMs=" << v.persistenceFilterMs << "\n";

        for (int s = 0; s < numSeeds; s++)
        {
            uint64_t seed = baseSeed + s;
            LgccSimConfig cfg;
            cfg.topology = "single";
            cfg.freqGhz = 140.0;
            cfg.numFlows = 1;
            cfg.durationS = 20.0;
            cfg.tauMs = 1.0;
            cfg.useRis = true;
            cfg.seed = seed;
            cfg.outputDir = outDir;
            cfg.deterministicBlockage = true;
            cfg.blockageTimes = {5.0, 10.0, 15.0};
            cfg.blockageDurationS = 0.010;
            cfg.blockageRampS = 0.00025;
            cfg.blockedRateFraction = 0.1;
            cfg.slopeMultiplier = v.slopeMultiplier;
            cfg.persistenceFilterMs = v.persistenceFilterMs;

            auto m = helper.RunFluidSimulation(cfg, 0);  // algId=0 = LGCC-P
            m.SaveToCsv(outDir + "/batchA_" + v.name + "_seed" + std::to_string(seed) + ".csv");

            if (s == 0)
            {
                std::cout << "    " << v.name << " seed=" << seed
                          << ": throughput=" << m.avgThroughput / 1e9
                          << " Gbps, maxQD=" << m.maxQueueDelay * 1e3
                          << " ms\n";
            }
        }
    }
    std::cout << "  Batch A complete.\n";
}

int
main (int argc, char* argv[])
{
    int scenario = 0; // 0 = all
    uint64_t seed = 42;
    int numSeeds = 10; // Paper Table II: at least 10 per scenario
    std::string outDir = "results";

    CommandLine cmd (__FILE__);
    cmd.AddValue ("scenario", "Scenario number (0=all, 1-6)", scenario);
    cmd.AddValue ("seed", "Base random seed", seed);
    cmd.AddValue ("seeds", "Number of seeds per scenario", numSeeds);
    cmd.AddValue ("output", "Output directory", outDir);
    cmd.AddValue ("gruWeights", "Path to trained GRU weights (S6 learned mode)", g_gruWeights);
    cmd.Parse (argc, argv);

    EnsureDir (outDir);

    std::cout << "============================================================\n";
    std::cout << "  Predictive LGCC for IMT-2030 Above-100-GHz Segments\n";
    std::cout << "  Paper Scenarios S1--S6\n";
    std::cout << "============================================================\n";

    auto runIf = [&] (int id, auto fn) {
        if (scenario == 0 || scenario == id)
        {
            fn (outDir, seed, numSeeds);
        }
    };

    runIf (1, RunScenarioS1);
    runIf (2, RunScenarioS2);
    runIf (3, RunScenarioS3);
    runIf (4, RunScenarioS4);
    runIf (5, RunScenarioS5);
    runIf (6, RunScenarioS6);
    runIf (7, RunBatchA);

    std::cout << "\nAll scenarios complete. Results in " << outDir << "/\n";

    Simulator::Destroy ();
    return 0;
}
