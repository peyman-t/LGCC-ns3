#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Reproduce every numeric constant used by the terminal mean-dynamics theory.

This script intentionally does not claim a relay-backlog invariant or a
small-gain result for the delayed, EWMA-smoothed implementation.  Chain-level
transients are evaluated empirically in E1, E2, E4, and E5.
"""
import math

PHI1, PHI2 = 10.0, 5.0
ALPHA = math.log(PHI2) / math.log(PHI1)
CAP_CLAMP = 0.99
A = 0.2
GAMMAS = (0.05, 0.30)

print(f"alpha = ln(5)/ln(10) = {ALPHA:.6f}")
print("\nTerminal mean equilibrium (capacity clamp = 0.99):")
for n in (2, 3, 5, 10, 20):
    pstar = 1.0 - (1.0 / n) ** ALPHA
    share = CAP_CLAMP * (1.0 - pstar) ** (1.0 / ALPHA)
    print(f"  N={n:2d}: p*={pstar:.4f}; x*/c={share:.6f}; target={CAP_CLAMP/n:.6f}")

print("\nAssumption check:")
pmax = 0.9
xmin_over_ctilde = 1.0 / 40.0
hmax = max(abs(math.log(1.0 - pmax)) / math.log(PHI2),
           math.log(1.0 / xmin_over_ctilde) / math.log(PHI1))
inv_log_phi1 = 1.0 / math.log(PHI1)
gain_product = max(GAMMAS) * (hmax + inv_log_phi1)
print(f"  |h|max = {hmax:.6f}")
print(f"  1/ln(phi1) = {inv_log_phi1:.6f}")
print(f"  gamma_init*(|h|max+1/ln(phi1)) = {gain_product:.6f} < 1")

print("\nFixed-gamma local linearization at the equilibrium:")
for gamma in GAMMAS:
    lam1 = 1.0 - A
    lam2 = 1.0 - gamma / math.log(PHI1)
    rho = max(lam1, lam2)
    tau = 1.0 / (1.0 - rho)
    settle_1pct = math.log(100.0) / (-math.log(rho))
    print(f"  gamma={gamma:.2f}: eigenvalues=({lam1:.4f},{lam2:.4f}), "
          f"rho={rho:.4f}, 1/e~{tau:.1f} updates, 1%~{settle_1pct:.1f} updates")


def psi(z):
    """Implemented relay backpressure curve, before the advertisement limiter."""
    if z <= 1.0:
        return 1.0
    if z <= 3.0:
        return 1.0 - 0.5 * ((z - 1.0) / 2.0) ** 1.1
    return 1.5 / z


print("\nImplemented raw relay backpressure ratio:")
for z in (0.0, 1.0, 2.0, 3.0, 4.6, 10.0):
    print(f"  psi({z:g})={float(psi(z)):.6f}")
print("  The EWMA, BDP floor, 24-kb/s floor, stale state, and asymmetric")
print("  drop/rise handling are implementation states; no invariant or")
print("  cascade-gain theorem is inferred from these pointwise values.")
