# Part B experiment summary

## Per-backend distribution (B13)

| algo | b0 (slow) | b1 | b2 | b3 | spread (pp) |
|---|---|---|---|---|---|
| least-depth | 14.2% | 35.8% | 35.8% | 14.2% | 21.63 |
| least-inflight | 21.7% | 26.2% | 26.4% | 25.7% | 4.68 |
| round-robin | 25.0% | 25.0% | 25.0% | 25.0% | 0.0 |

## Average HEALTH queue depth per backend (healthy probes)

| algo | b0 | b1 | b2 | b3 |
|---|---|---|---|---|
| least-depth | 0.33 | 0.0 | 0.0 | 0.33 |
| least-inflight | 0.33 | 0.0 | 0.67 | 0.0 |
| round-robin | 0.0 | 1.0 | 0.0 | 0.0 |
