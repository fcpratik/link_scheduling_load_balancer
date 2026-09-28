# Part A experiment summary

Q = 8192 bytes, N = 2000 requests/run, 20 seed files excluded.

## Per-run (A28)

| run | server_threads | waiting p50 (ms) | waiting p99 (ms) | throughput (req/s) | A14 fired |
|---|---|---|---|---|---|
| fcfs | 4 | 0.2114 | 1.9426 | 8765 | 0 |
| sjf | 4 | 0.1032 | 3.9399 | 8026 | 0 |
| rr | 4 | 0.0442 | 0.1608 | 8116 | 1100 |
| drr | 4 | 0.0437 | 0.1572 | 8412 | 0 |
| fcfs_st1 | 1 | 1.7336 | 6.1084 | 3518 | 0 |
| rr_st1 | 1 | 0.2597 | 0.6151 | 3209 | 1120 |

## Normalised slowdown, median ns/byte (A21, reference config)

| policy | small | medium | large | longline |
|---|---|---|---|---|
| fcfs | 274.01 | 18.55 | 8.36 | 2.32 |
| sjf | 137.46 | 14.89 | 11.25 | 7.66 |
| rr | 117.04 | 16.84 | 14.50 | 5.46 |
| drr | 114.14 | 15.67 | 14.49 | 6.54 |

## Normalised slowdown, p99 ns/byte (A21, reference config)

| policy | small | medium | large | longline |
|---|---|---|---|---|
| fcfs | 1812.89 | 69.21 | 34.12 | 15.21 |
| sjf | 1195.92 | 63.95 | 36.62 | 39.91 |
| rr | 254.37 | 40.14 | 34.73 | 17.85 |
| drr | 249.98 | 41.06 | 33.24 | 14.44 |

## RR vs DRR (A29)

| class | rr forfeited | drr forfeited |
|---|---|---|
| small | 0 | 0 |
| medium | 27745 | 0 |
| large | 131565 | 0 |
| longline | 0 | 0 |

A14 fired: rr = 1100, drr = 0
