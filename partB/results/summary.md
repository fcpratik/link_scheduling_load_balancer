# Part B experiment summary

## Per-backend distribution (B13)

| algo | b0 (slow) | b1 | b2 | b3 | spread (pp) |
|---|---|---|---|---|---|
| least-depth | 16.7% | 50.0% | 16.6% | 16.7% | 33.36 |
| least-inflight | 21.6% | 25.3% | 26.0% | 27.1% | 5.49 |
| round-robin | 25.0% | 25.0% | 25.0% | 25.0% | 0.0 |

## Average HEALTH queue depth per backend (healthy probes)

| algo | b0 | b1 | b2 | b3 |
|---|---|---|---|---|
| least-depth | 0.33 | 0.0 | 0.33 | 0.33 |
| least-inflight | 1.0 | 0.0 | 0.33 | 0.0 |
| round-robin | 0.0 | 0.0 | 0.0 | 0.0 |
