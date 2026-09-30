# Part B experiment summary

## Per-backend distribution (B13)

| algo | b0 (slow) | b1 | b2 | b3 | spread (pp) |
|---|---|---|---|---|---|
| least-depth | 21.1% | 22.1% | 34.7% | 22.1% | 13.55 |
| least-inflight | 22.8% | 24.4% | 26.0% | 26.8% | 3.97 |
| round-robin | 25.0% | 25.0% | 25.0% | 25.0% | 0.0 |

## Average HEALTH queue depth per backend (healthy probes)

| algo | b0 | b1 | b2 | b3 |
|---|---|---|---|---|
| least-depth | 2.0 | 0.5 | 0.0 | 0.5 |
| least-inflight | 1.0 | 0.67 | 0.0 | 0.0 |
| round-robin | 0.0 | 0.0 | 0.0 | 0.0 |
