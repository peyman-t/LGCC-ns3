// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Peyman Teymoori

/**
 * gen-predictor-data.cc
 *
 * Training-data generator for the learned (GRU) blockage predictor.
 *
 * Drives the SubThzChannel fluid model (the same channel/precursor model the
 * predictor observes at run time) over a configurable set of seeds and logs the
 * per-step cross-layer observation vector together with the realized link
 * state. The Python trainer builds windowed (observation -> future-blockage)
 * samples from these traces.
 *
 * The channel configuration mirrors LgccSubthzHelper::SetupLoops for the
 * sub-THz loop (Default140GHz/Default220GHz factory + lambdaB + RIS), so the
 * training distribution matches what each predictive loop sees in S2/S4/S6.
 *
 * Usage:
 *   ./ns3 run "gen-predictor-data --freq=140 --lambdaB=1.0 \
 *       --startSeed=1000 --numSeeds=30 --duration=20 --tag=train --outDir=results/predictor_data"
 */

#include "ns3/core-module.h"
#include "ns3/sub-thz-channel.h"

#include <fstream>
#include <sys/stat.h>

using namespace ns3;

int
main(int argc, char* argv[])
{
    double freqGhz = 140.0;
    double lambdaB = 1.0;
    double durationS = 20.0;
    double dtMs = 0.1;
    uint64_t startSeed = 1000;
    int numSeeds = 30;
    bool useRis = true;
    std::string outDir = "results/predictor_data";
    std::string tag = "train";

    CommandLine cmd(__FILE__);
    cmd.AddValue("freq", "Carrier frequency in GHz (140 or 220)", freqGhz);
    cmd.AddValue("lambdaB", "Blockage arrival rate (events/s)", lambdaB);
    cmd.AddValue("duration", "Trace duration per seed (s)", durationS);
    cmd.AddValue("dtMs", "Fluid time step (ms)", dtMs);
    cmd.AddValue("startSeed", "First seed", startSeed);
    cmd.AddValue("numSeeds", "Number of seeds", numSeeds);
    cmd.AddValue("ris", "Enable RIS (1=yes, 0=no)", useRis);
    cmd.AddValue("outDir", "Output directory", outDir);
    cmd.AddValue("tag", "Filename tag (train/val/test)", tag);
    cmd.Parse(argc, argv);

    mkdir("results", 0755);
    mkdir(outDir.c_str(), 0755);

    double dt = dtMs / 1000.0;
    int totalSteps = static_cast<int>(durationS / dt);

    for (int s = 0; s < numSeeds; s++)
    {
        uint64_t seed = startSeed + static_cast<uint64_t>(s);

        SubThzChannelParams params = (freqGhz > 200)
                                         ? SubThzChannelParams::Default220GHz()
                                         : SubThzChannelParams::Default140GHz();
        params.lambdaB = lambdaB;
        if (!useRis)
        {
            params.risElements = 0;
        }

        Ptr<SubThzChannel> ch = CreateObject<SubThzChannel>();
        ch->Initialize(params, seed);
        double losCap = ch->GetLosCapacityBps();

        char fname[1024];
        snprintf(fname,
                 sizeof(fname),
                 "%s/%s_%dGHz_seed%lu.csv",
                 outDir.c_str(),
                 tag.c_str(),
                 static_cast<int>(freqGhz),
                 static_cast<unsigned long>(seed));
        std::ofstream out(fname);
        out << "t,rsrpNorm,angDeg,snrDeriv,blocked,precursor,cap,losCap\n";
        out.setf(std::ios::fixed);

        for (int step = 0; step < totalSteps; step++)
        {
            double t = step * dt;
            ch->FluidStep(t, dt);
            BeamState bs = ch->GetBeamState();
            int blocked = (ch->GetLinkState() == SubThzLinkState::BLOCKED) ? 1 : 0;
            int prec = ch->InPrecursorPhase() ? 1 : 0;
            double cap = ch->GetCurrentCapacityBps();
            out.precision(6);
            out << t << "," << bs.rsrpNorm << "," << bs.angularOffsetDeg << ","
                << bs.snrDerivative << "," << blocked << "," << prec << ","
                << cap << "," << losCap << "\n";
        }
        out.close();
        Simulator::Destroy();
        std::cerr << "  [" << tag << " " << static_cast<int>(freqGhz)
                  << "GHz] seed " << seed << " done\r" << std::flush;
    }
    std::cerr << "\n";
    return 0;
}
