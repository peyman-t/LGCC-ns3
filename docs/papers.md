# Paper-to-code map

## Predictive LGCC companion

**Predictive Logistic-Growth Congestion Control for Fast-Varying Wireless
Bottlenecks**, Peyman Teymoori.

- Fluid and predictor models: `ns-3-external-contrib/lgcc-subthz/model/`
- Fluid experiment runner: `lgcc-experiment-runner`
- Packet runner used for the refreshed evaluation: `ton-lgcc-loop`
- Additional packet runner: `ton-packet-eval`
- Run and analysis scripts: `experiments/predictive-lgcc/`
- Trained GRU weights: `ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt`

## Chained split transport

**Multi-Flow Dynamics of Chained Split Transport: Terminal Stability,
Coexistence, and Protocol Design**, Peyman Teymoori.

- Congestion control: `model/tcp-lgcc-loop.{h,cc}`
- Split relay: `model/lgcc-relay-app.{h,cc}`
- Terminal marking: `model/lgcc-proxy-queue-disc.{h,cc}`
- Two-loop runner: `ton-lgcc-chain`
- Three-loop runner: `ton-lgcc-chain3`
- Standard-TCP split baseline: `ton-split-chain`
- Coexistence and churn runner: `ton-chain-coexist`
- Run and analysis scripts: `experiments/chained-transport/`

All published runs target the pinned ns-3.46.1 submodule. The predictive and
chained paper tags will be added when the corresponding artifact versions are
frozen.
