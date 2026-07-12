# Chained-transport experiments

Configure the requested build profile before starting a campaign:

```bash
bash tools/configure.sh default
NS3_DIR="$PWD/ns-3-dev" \
  bash experiments/chained-transport/scripts/run_chain2_matrix.sh chain2
```

The extension campaign was run with the optimized profile:

```bash
bash tools/configure.sh optimized
for category in highn e2 e5 fairness relay; do
  NS3_DIR="$PWD/ns-3-dev" \
    bash experiments/chained-transport/scripts/run_extension_matrix.sh \
      chain2_extension "$category"
done
```

Both matrix scripts refuse to mix new outputs with a non-empty results
directory and verify their exact expected CSV counts.
