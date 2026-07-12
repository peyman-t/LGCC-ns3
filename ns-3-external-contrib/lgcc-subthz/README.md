# lgcc-subthz ns-3 module

This external contrib module contains the fluid and packet-level LGCC models,
the predictive blockage model, full-TCP chained split transport, examples, and
paper experiment runners.

The module targets the repository's pinned ns-3.46.1 submodule. Its in-band
receive-window feedback requires the small patch documented in
`patches/README.md`; `tools/configure.sh` applies it automatically. Configure
with examples enabled before building:

```bash
cd ns-3-dev
./ns3 configure -d default --enable-examples --enable-tests
./ns3 build lgcc-subthz
```

Important targets are `lgcc-experiment-runner`, `lgcc-packet-s1`,
`ton-lgcc-loop`, `ton-packet-eval`, `ton-lgcc-chain`, `ton-lgcc-chain3`,
`ton-split-chain`, and `ton-chain-coexist`.

The defaults encode the historical experiment setup. New studies should pass
parameters explicitly and record the repository commit, ns-3 submodule commit,
command line, RNG seed/run, compiler, and build profile.
