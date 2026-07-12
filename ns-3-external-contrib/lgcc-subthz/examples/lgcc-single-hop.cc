// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * lgcc-single-hop.cc
 *
 * Example: Single-hop sub-THz simulation.
 *
 * Topology: Source -> [sub-THz link] -> Destination
 *
 * This demonstrates the basic LGCC-P simulation over a 140 GHz link
 * with blockage events and RIS recovery.
 *
 * Usage:
 *   ./ns3 run "lgcc-single-hop --freq=140 --lambdaB=1.0 --tau=5 --ris=1"
 */

#include "ns3/core-module.h"
#include "ns3/lgcc-subthz-helper.h"

using namespace ns3;

int
main (int argc, char* argv[])
{
    LgccSimConfig cfg;
    cfg.topology = "single";
    cfg.numFlows = 1;
    cfg.durationS = 10.0;
    cfg.freqGhz = 140.0;
    cfg.lambdaB = 1.0;
    cfg.useRis = true;
    cfg.tauMs = 5.0;
    cfg.seed = 42;
    cfg.outputDir = "results";

    CommandLine cmd (__FILE__);
    cmd.AddValue ("freq", "Carrier frequency in GHz (140 or 220)", cfg.freqGhz);
    cmd.AddValue ("flows", "Number of concurrent flows", cfg.numFlows);
    cmd.AddValue ("duration", "Simulation duration in seconds", cfg.durationS);
    cmd.AddValue ("lambdaB", "Blockage arrival rate (events/s)", cfg.lambdaB);
    cmd.AddValue ("ris", "Enable RIS (1=yes, 0=no)", cfg.useRis);
    cmd.AddValue ("tau", "Prediction horizon in ms", cfg.tauMs);
    cmd.AddValue ("seed", "Random seed", cfg.seed);
    cmd.AddValue ("output", "Output directory", cfg.outputDir);
    cmd.Parse (argc, argv);

    std::cout << "============================================\n";
    std::cout << "  LGCC Sub-THz Single-Hop Simulation (ns-3)\n";
    std::cout << "============================================\n\n";
    std::cout << "Configuration:\n";
    std::cout << "  Frequency:    " << cfg.freqGhz << " GHz\n";
    std::cout << "  Flows:        " << cfg.numFlows << "\n";
    std::cout << "  Duration:     " << cfg.durationS << " s\n";
    std::cout << "  Blockage λ_B: " << cfg.lambdaB << " events/s\n";
    std::cout << "  RIS:          " << (cfg.useRis ? "Yes" : "No") << "\n";
    std::cout << "  Pred. τ:      " << cfg.tauMs << " ms\n";
    std::cout << "  Seed:         " << cfg.seed << "\n\n";

    LgccSubthzHelper helper;
    auto results = helper.RunAllAlgorithms (cfg);

    // Save results
    for (auto& m : results)
    {
        std::string fname = cfg.outputDir + "/" + m.algorithmName +
                            "_single_" + std::to_string ((int)cfg.freqGhz) + "GHz.csv";
        m.SaveToCsv (fname);
    }

    LgccSubthzHelper::PrintSummaryTable (results);
    LgccSubthzHelper::SaveLatexTable (results, cfg.outputDir + "/table_single.tex");

    std::cout << "Results saved to " << cfg.outputDir << "/\n";

    Simulator::Destroy ();
    return 0;
}
