#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""
train_predictor.py

Train the GRU blockage predictor used by the "learned" (LGCC-P) mode.

The GRU forward pass here is bit-for-bit identical to BlockagePredictor::
GruInference() in model/blockage-predictor.cc (gates z, r, candidate h with
the update h = (1-z)*h_prev + z*tanh(Wh x + Uh (r*h_prev) + bh)).  Inputs are
z-scored for training stability; the normalisation is then *folded* into the
exported input-to-hidden weights and biases so the C++ inference can keep using
raw [rsrpNorm, angOffsetDeg, snrDeriv] observations with no code change.

Training labels are a pure realised-future-blockage indicator:
    y = 1  (LoS)        if the Markov link state is *not* BLOCKED anywhere in
                        the look-ahead window (t, t+H],
    y = 0  (blocked-soon) otherwise.
This uses only the realised blockage trace (not the simulator's hidden
precursor flag), so the predictor performs a genuine short-horizon forecast
from cross-layer observations.  H is the forecast look-ahead in steps.

Usage:
    python3 train_predictor.py --data results/predictor_data \
        --H 20 --epochs 25 --out model/gru_weights.txt
"""
import argparse
import glob
import os
import sys

import numpy as np
import pandas as pd

INPUT_DIM = 3
HIDDEN_DIM = 32
WINDOW_LEN = 50


# ----------------------------------------------------------------------
#  Data loading: build (window, label) samples from per-seed CSV traces
# ----------------------------------------------------------------------
def build_samples(files, H, win=WINDOW_LEN, stride=4, neg_per_pos=3.0, rng=None):
    """Return X [N,win,3] raw observations and y [N] labels.

    Subsampling is done *per file* (all blocked-soon windows + neg_per_pos
    negatives) so overlapping windows are never all materialised at once.
    """
    if rng is None:
        rng = np.random.default_rng(0)
    Xs, ys = [], []
    cols = ["rsrpNorm", "angDeg", "snrDeriv", "blocked"]
    for f in files:
        d = pd.read_csv(f, usecols=cols).values
        T = len(d)
        if T < win + H + 2:
            continue
        obs = d[:, 0:3]                       # [T,3] raw observations
        blocked = (d[:, 3] == 1)
        idx = np.arange(win - 1, T - H - 1, stride)
        future_blocked = np.zeros(len(idx), dtype=bool)
        for h in range(1, H + 1):
            future_blocked |= blocked[idx + h]
        pos = idx[future_blocked]             # blocked-soon -> label 0
        neg = idx[~future_blocked]            # LoS-ahead   -> label 1
        keep = min(len(neg), int(len(pos) * neg_per_pos)) if len(pos) else min(len(neg), 200)
        if len(neg) and keep > 0:
            neg = rng.choice(neg, size=keep, replace=False)
        for i in pos:
            Xs.append(obs[i - win + 1: i + 1]); ys.append(0)
        for i in neg:
            Xs.append(obs[i - win + 1: i + 1]); ys.append(1)
    X = np.asarray(Xs, dtype=np.float64)
    y = np.asarray(ys, dtype=np.int8)
    perm = rng.permutation(len(y))
    return X[perm], y[perm]


# ----------------------------------------------------------------------
#  GRU forward (matches C++ GruInference) + manual BPTT, batched
# ----------------------------------------------------------------------
def sigmoid(x):
    return 1.0 / (1.0 + np.exp(-np.clip(x, -30, 30)))


class GRU:
    def __init__(self, rng):
        s = 0.1
        self.Wz = rng.normal(0, s, (HIDDEN_DIM, INPUT_DIM))
        self.Wr = rng.normal(0, s, (HIDDEN_DIM, INPUT_DIM))
        self.Wh = rng.normal(0, s, (HIDDEN_DIM, INPUT_DIM))
        self.Uz = rng.normal(0, s, (HIDDEN_DIM, HIDDEN_DIM))
        self.Ur = rng.normal(0, s, (HIDDEN_DIM, HIDDEN_DIM))
        self.Uh = rng.normal(0, s, (HIDDEN_DIM, HIDDEN_DIM))
        self.bz = np.zeros(HIDDEN_DIM)
        self.br = np.zeros(HIDDEN_DIM)
        self.bh = np.zeros(HIDDEN_DIM)
        self.Wout = rng.normal(0, s, HIDDEN_DIM)
        self.bout = 0.0

    def params(self):
        return ["Wz", "Wr", "Wh", "Uz", "Ur", "Uh", "bz", "br", "bh", "Wout", "bout"]

    def forward(self, X, cache=False):
        """X: [B,T,3] -> probs [B]. Optionally return caches for backward."""
        B, T, _ = X.shape
        h = np.zeros((B, HIDDEN_DIM))
        steps = []
        for t in range(T):
            x = X[:, t, :]                                  # [B,3]
            az = x @ self.Wz.T + h @ self.Uz.T + self.bz
            ar = x @ self.Wr.T + h @ self.Ur.T + self.br
            z = sigmoid(az)
            r = sigmoid(ar)
            rh = r * h
            ah = x @ self.Wh.T + rh @ self.Uh.T + self.bh
            hc = np.tanh(ah)
            h_new = (1.0 - z) * h + z * hc
            if cache:
                steps.append(dict(x=x, h_prev=h, z=z, r=r, rh=rh, hc=hc))
            h = h_new
        logit = h @ self.Wout + self.bout
        p = sigmoid(logit)
        if cache:
            return p, (steps, h, logit)
        return p

    def backward(self, X, y, caches, cw_pos=1.0, cw_neg=1.0):
        steps, hT, logit = caches
        B, T, _ = X.shape
        p = sigmoid(logit)
        # weighted BCE: target = y (1=LoS,0=blocked). dL/dlogit = (p - y)*w
        w = np.where(y == 0, cw_pos, cw_neg)               # weight on blocked-soon class
        dlogit = (p - y) * w / B
        g = {k: np.zeros_like(getattr(self, k)) for k in self.params()}
        g["Wout"] += dlogit @ hT
        g["bout"] += dlogit.sum()
        dh = np.outer(dlogit, self.Wout)                   # [B,H]
        for t in reversed(range(T)):
            c = steps[t]
            x, h_prev, z, r, rh, hc = c["x"], c["h_prev"], c["z"], c["r"], c["rh"], c["hc"]
            # h = (1-z)*h_prev + z*hc
            dz = dh * (hc - h_prev)
            dhc = dh * z
            dh_prev = dh * (1.0 - z)
            # hc = tanh(ah)
            dah = dhc * (1.0 - hc * hc)
            g["Wh"] += dah.T @ x
            g["bh"] += dah.sum(0)
            g["Uh"] += dah.T @ rh
            drh = dah @ self.Uh
            dr = drh * h_prev
            dh_prev += drh * r
            # z = sigmoid(az)
            daz = dz * z * (1.0 - z)
            g["Wz"] += daz.T @ x
            g["bz"] += daz.sum(0)
            g["Uz"] += daz.T @ h_prev
            dh_prev += daz @ self.Uz
            # r = sigmoid(ar)
            dar = dr * r * (1.0 - r)
            g["Wr"] += dar.T @ x
            g["br"] += dar.sum(0)
            g["Ur"] += dar.T @ h_prev
            dh_prev += dar @ self.Ur
            dh = dh_prev
        return g


# ----------------------------------------------------------------------
#  Gradient check (finite differences) on a tiny net
# ----------------------------------------------------------------------
def grad_check():
    rng = np.random.default_rng(1)
    net = GRU(rng)
    B, T = 3, 6
    X = rng.normal(0, 1, (B, T, INPUT_DIM))
    y = rng.integers(0, 2, B).astype(np.float64)
    _, caches = net.forward(X, cache=True)
    g = net.backward(X, y, caches)

    def loss(net):
        p = np.clip(net.forward(X), 1e-9, 1 - 1e-9)
        return -np.mean(y * np.log(p) + (1 - y) * np.log(1 - p))

    eps = 1e-5
    max_err = 0.0
    for k in net.params():
        P = getattr(net, k)
        G = np.asarray(g[k])
        if np.ndim(P) == 0:  # scalar (bout)
            base = float(P)
            setattr(net, k, base + eps); lp = loss(net)
            setattr(net, k, base - eps); lm = loss(net)
            setattr(net, k, base)
            num = (lp - lm) / (2 * eps); gi = float(G.ravel()[0])
            max_err = max(max_err, abs(num - gi) / (abs(num) + abs(gi) + 1e-12))
        else:
            Gf = G.reshape(-1)
            for i in range(min(P.size, 6)):
                old = P.flat[i]
                P.flat[i] = old + eps; lp = loss(net)
                P.flat[i] = old - eps; lm = loss(net)
                P.flat[i] = old
                num = (lp - lm) / (2 * eps)
                max_err = max(max_err, abs(num - Gf[i]) / (abs(num) + abs(Gf[i]) + 1e-12))
    return max_err


# ----------------------------------------------------------------------
#  Adam optimiser
# ----------------------------------------------------------------------
class Adam:
    def __init__(self, net, lr=3e-3):
        self.net, self.lr = net, lr
        self.m = {k: np.zeros_like(getattr(net, k)) for k in net.params()}
        self.v = {k: np.zeros_like(getattr(net, k)) for k in net.params()}
        self.t = 0

    def step(self, g, b1=0.9, b2=0.999, eps=1e-8):
        self.t += 1
        for k in self.net.params():
            self.m[k] = b1 * self.m[k] + (1 - b1) * g[k]
            self.v[k] = b2 * self.v[k] + (1 - b2) * (g[k] ** 2)
            mh = self.m[k] / (1 - b1 ** self.t)
            vh = self.v[k] / (1 - b2 ** self.t)
            setattr(self.net, k, getattr(self.net, k) - self.lr * mh / (np.sqrt(vh) + eps))


def auc_score(y, p):
    # y: 1=LoS positive label; rank-based AUC for detecting LoS
    order = np.argsort(p)
    ranks = np.empty(len(p)); ranks[order] = np.arange(1, len(p) + 1)
    n_pos = (y == 1).sum(); n_neg = (y == 0).sum()
    if n_pos == 0 or n_neg == 0:
        return float("nan")
    return (ranks[y == 1].sum() - n_pos * (n_pos + 1) / 2) / (n_pos * n_neg)


# ----------------------------------------------------------------------
#  Weight export with normalisation folded into input weights
# ----------------------------------------------------------------------
def export_weights(net, mu, sigma, path):
    """Fold x_norm=(x-mu)/sigma into Wz/Wr/Wh,bz/br/bh so C++ uses raw inputs."""
    Wz = net.Wz / sigma[None, :]
    Wr = net.Wr / sigma[None, :]
    Wh = net.Wh / sigma[None, :]
    bz = net.bz - Wz @ mu
    br = net.br - Wr @ mu
    bh = net.bh - Wh @ mu
    tensors = [("Wz", Wz), ("Wr", Wr), ("Wh", Wh),
               ("Uz", net.Uz), ("Ur", net.Ur), ("Uh", net.Uh),
               ("bz", bz), ("br", br), ("bh", bh),
               ("Wout", net.Wout), ("bout", np.array([net.bout]))]
    with open(path, "w") as fp:
        fp.write("# GRU blockage-predictor weights (folded-normalisation, raw-input)\n")
        fp.write(f"INPUT_DIM {INPUT_DIM}\nHIDDEN_DIM {HIDDEN_DIM}\n")
        for name, M in tensors:
            fp.write(name + " " + " ".join(f"{v:.8e}" for v in M.ravel()) + "\n")
    return Wz, Wr, Wh, bz, br, bh


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default="results/predictor_data")
    ap.add_argument("--H", type=int, default=20, help="forecast look-ahead (steps)")
    ap.add_argument("--epochs", type=int, default=15)
    ap.add_argument("--batch", type=int, default=512)
    ap.add_argument("--lr", type=float, default=3e-3)
    ap.add_argument("--stride", type=int, default=10, help="window stride (steps)")
    ap.add_argument("--neg-per-pos", type=float, default=2.0)
    ap.add_argument("--maxtrain", type=int, default=250000)
    ap.add_argument("--maxval", type=int, default=120000)
    ap.add_argument("--out", default="model/gru_weights.txt")
    ap.add_argument("--seed", type=int, default=0)
    args = ap.parse_args()

    err = grad_check()
    print(f"[grad-check] max relative error = {err:.2e} "
          f"({'PASS' if err < 1e-4 else 'FAIL'})")
    if err >= 1e-4:
        sys.exit("BPTT gradient check failed; aborting.")

    rng = np.random.default_rng(args.seed)
    tr_files = sorted(glob.glob(os.path.join(args.data, "train_*GHz_seed*.csv")))
    va_files = sorted(glob.glob(os.path.join(args.data, "val_*GHz_seed*.csv")))
    print(f"train traces: {len(tr_files)} | val traces: {len(va_files)} | H={args.H}")
    Xtr, ytr = build_samples(tr_files, args.H, stride=args.stride,
                             neg_per_pos=args.neg_per_pos, rng=rng)
    Xva, yva = build_samples(va_files, args.H, stride=args.stride,
                             neg_per_pos=args.neg_per_pos, rng=rng)
    if len(ytr) > args.maxtrain:
        sel = rng.choice(len(ytr), size=args.maxtrain, replace=False)
        Xtr, ytr = Xtr[sel], ytr[sel]
    if len(yva) > args.maxval:
        sel = rng.choice(len(yva), size=args.maxval, replace=False)
        Xva, yva = Xva[sel], yva[sel]
    print(f"train samples: {len(ytr)} (LoS={int((ytr==1).sum())}, "
          f"blocked-soon={int((ytr==0).sum())}) | val samples: {len(yva)}")

    # normalisation from training observations
    flat = Xtr.reshape(-1, INPUT_DIM)
    mu = flat.mean(0); sigma = flat.std(0) + 1e-8
    Xtr_n = (Xtr - mu) / sigma
    Xva_n = (Xva - mu) / sigma

    # class weights for weighted BCE (upweight rare blocked-soon class)
    n_pos = (ytr == 0).sum(); n_neg = (ytr == 1).sum()
    cw_pos = (n_pos + n_neg) / (2.0 * max(n_pos, 1))
    cw_neg = (n_pos + n_neg) / (2.0 * max(n_neg, 1))

    net = GRU(rng)
    opt = Adam(net, lr=args.lr)
    N = len(ytr)
    best_auc, best = -1, None
    for ep in range(args.epochs):
        perm = rng.permutation(N)
        for i in range(0, N, args.batch):
            b = perm[i:i + args.batch]
            Xb = Xtr_n[b]; yb = ytr[b].astype(np.float64)
            _, caches = net.forward(Xb, cache=True)
            g = net.backward(Xb, yb, caches, cw_pos=cw_pos, cw_neg=cw_neg)
            opt.step(g)
        pva = net.forward(Xva_n)
        auc = auc_score(yva, pva)
        # operating-point metrics at pLos<0.7 => predict blocked-soon
        pred_blk = pva < 0.7
        tp = int((pred_blk & (yva == 0)).sum()); fp = int((pred_blk & (yva == 1)).sum())
        fn = int((~pred_blk & (yva == 0)).sum())
        prec = tp / (tp + fp + 1e-9); rec = tp / (tp + fn + 1e-9)
        print(f"  epoch {ep+1:2d}: val AUC={auc:.4f}  "
              f"blocked-soon P={prec:.3f} R={rec:.3f}")
        if auc > best_auc:
            best_auc = auc
            best = {k: getattr(net, k).copy() if hasattr(getattr(net, k), "copy")
                    else getattr(net, k) for k in net.params()}
    # restore best
    for k in net.params():
        setattr(net, k, best[k])
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    export_weights(net, mu, sigma, args.out)
    np.savez(args.out + ".npz", mu=mu, sigma=sigma,
             **{k: getattr(net, k) for k in net.params()})
    print(f"[done] best val AUC={best_auc:.4f}; weights -> {args.out}")
    print(f"[norm] mu={mu}, sigma={sigma}")


if __name__ == "__main__":
    main()
