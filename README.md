# LGCC for ns-3

Research implementation of Logistic-Growth Chain Control (LGCC), predictive
LGCC, and chained split transport for ns-3. The repository keeps the LGCC code
separate from upstream ns-3 and pins the simulator revision used by the papers.

## Reproducible environment

- ns-3: **3.46.1**, Git commit `51387bce`
- Primary environment: Ubuntu/WSL2
- Minimum toolchain used by ns-3.46.1: GCC 11, CMake 3.20, Python 3.8

Upstream ns-3 is a Git submodule in `ns-3-dev`. LGCC is stored in
`ns-3-external-contrib/lgcc-subthz`; ns-3 discovers this sibling directory.
A single explicit patch exposes the peer receive window through
`TcpSocketState`, which LGCC uses as its in-band carrying-capacity signal. See
`patches/README.md` for its scope and provenance.

## Quick start

```bash
git clone --recurse-submodules https://github.com/peyman-t/LGCC-ns3.git
cd LGCC-ns3
bash tools/configure.sh default
bash tools/smoke-test.sh
```

If the repository was cloned without submodules:

```bash
git submodule update --init --recursive
```

Build a particular executable with, for example:

```bash
cd ns-3-dev
./ns3 build ton-lgcc-loop
./ns3 run "ton-lgcc-loop --simTime=1 --output=/tmp/lgcc.csv"
```

## Repository map

- `ns-3-external-contrib/lgcc-subthz`: canonical ns-3 module and executable examples.
- `patches`: the minimal, versioned ns-3 integration patch.
- `experiments/predictive-lgcc`: predictive-paper run and analysis scripts.
- `experiments/chained-transport`: chained-transport matrices and analysis.
- `data`: dataset policy and archival links.
- `docs/papers.md`: mapping from papers to code and experiment entry points.

The multi-gigabyte raw result directory is deliberately not tracked by Git.
Experiment scripts write under `ns-3-dev/results/`, which is contained inside
the submodule worktree and remains uncommitted.

## Versioning policy

The exact paper artifacts will be marked with immutable Git tags. Simulator
upgrades are made by pull request, tested separately, and never silently
replace the ns-3.46.1 paper baseline.

## Licensing and citation

Software is licensed under `GPL-2.0-only`. Original documentation, generated
plots, and datasets are licensed under `CC-BY-4.0`; see `LICENSES/` and
`CITATION.cff`. Trained weight files under the module's `model/` directory are
treated as data and licensed under `CC-BY-4.0`.
