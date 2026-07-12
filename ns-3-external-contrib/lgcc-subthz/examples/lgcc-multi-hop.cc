// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-multi-hop.cc
 *
 * Example: Multi-hop sub-THz simulation.
 *
 * Topology: Source -> [wired] -> Proxy1 -> [140 GHz] -> Proxy2 -> [220 GHz] -> Dest
 *
 * Demonstrates LGCC carrying capacity chaining across heterogeneous links.
 *
 * Usage:
 *   ./ns3 run "lgcc-multi-hop --lambdaB=1.0 --tau=5 --flows=1"
 */

#include "ns3/core-module.h"
#include "ns3/lgcc-subthz-helper.h"

using namespace ns3;

int
main (int argc, char* argv[])
{
    LgccSimConfig cfg;
    cfg.topology = "multihop";
    cfg.numFlows = 1;
    cfg.durationS = 10.0;
    cfg.freqGhz = 140.0;
    cfg.lambdaB = 1.0;
    cfg.useRis = true;
    cfg.tauMs = 5.0;
    cfg.seed = 42;
    cfg.outputDir = "results";

    CommandLine cmd (__FILE__);
    cmd.AddValue ("flows", "Number of concurrent flows", cfg.numFlows);
    cmd.AddValue ("duration", "Simulation duration in seconds", cfg.durationS);
    cmd.AddValue ("lambdaB", "Blockage arrival rate (events/s)", cfg.lambdaB);
    cmd.AddValue ("ris", "Enable RIS (1=yes, 0=no)", cfg.useRis);
    cmd.AddValue ("tau", "Prediction horizon in ms", cfg.tauMs);
    cmd.AddValue ("seed", "Random seed", cfg.seed);
    cmd.AddValue ("output", "Output directory", cfg.outputDir);
    cmd.Parse (argc, argv);

    std::cout << "============================================\n";
    std::cout << "  LGCC Sub-THz Multi-Hop Simulation (ns-3)\n";
    std::cout << "============================================\n\n";
    std::cout << "Configuration:\n";
    std::cout << "  Topology:     wired -> 140GHz -> 220GHz\n";
    std::cout << "  Flows:        " << cfg.numFlows << "\n";
    std::cout << "  Duration:     " << cfg.durationS << " s\n";
    std::cout << "  Blockage λ_B: " << cfg.lambdaB << " events/s (×1.5 at 220GHz)\n";
    std::cout << "  RIS:          " << (cfg.useRis ? "Yes" : "No") << "\n";
    std::cout << "  Pred. τ:      " << cfg.tauMs << " ms\n\n";

    LgccSubthzHelper helper;
    auto results = helper.RunAllAlgorithms (cfg);

    for (auto& m : results)
    {
        std::string fname = cfg.outputDir + "/" + m.algorithmName + "_multihop.csv";
        m.SaveToCsv (fname);
    }

    LgccSubthzHelper::PrintSummaryTable (results);
    LgccSubthzHelper::SaveLatexTable (results, cfg.outputDir + "/table_multihop.tex");

    std::cout << "Results saved to " << cfg.outputDir << "/\n";

    Simulator::Destroy ();
    return 0;
}
