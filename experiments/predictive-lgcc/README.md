# Predictive LGCC experiments

Run scripts expect `NS3_DIR` to point to a configured ns-3 tree. If omitted,
they use this repository's `ns-3-dev` submodule.

```bash
bash tools/configure.sh default
bash experiments/predictive-lgcc/scripts/run_full_eval.sh
```

The complete evaluation is computationally expensive. Use
`tools/smoke-test.sh` when checking a change locally or in CI.

Analysis scripts consume CSV traces and generate the paper figures and LaTeX
table fragments. Python dependencies include NumPy, pandas, and Matplotlib.

Install the analysis environment with:

```bash
python3 -m venv .venv
. .venv/bin/activate
python -m pip install -r requirements-analysis.txt
```
