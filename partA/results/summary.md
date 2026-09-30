# Part A experiment summary

Q = 8192 bytes, N = 2000 requests/run, 20 seed files excluded.

## Per-run (A28)

| run | server_threads | waiting p50 (ms) | waiting p99 (ms) | throughput (req/s) | A14 fired |
|---|---|---|---|---|---|
| fcfs | 4 | 0.1488 | 2.5960 | 7616 | 0 |
| sjf | 4 | 0.0969 | 2.9997 | 9448 | 0 |
| rr | 4 | 0.0487 | 0.1752 | 8066 | 1100 |
| drr | 4 | 0.0392 | 0.1565 | 8603 | 0 |
| fcfs_st1 | 1 | 1.9684 | 6.1918 | 3298 | 0 |
| rr_st1 | 1 | 0.2987 | 0.7528 | 2776 | 1120 |

## Normalised slowdown, median ns/byte (A21, reference config)

| policy | small | medium | large | longline |
|---|---|---|---|---|
| fcfs | 243.73 | 17.02 | 9.36 | 1.98 |
| sjf | 126.14 | 13.28 | 10.20 | 5.92 |
| rr | 121.54 | 17.30 | 13.56 | 5.39 |
| drr | 110.50 | 15.65 | 11.55 | 5.68 |

## Normalised slowdown, p99 ns/byte (A21, reference config)

| policy | small | medium | large | longline |
|---|---|---|---|---|
| fcfs | 2960.67 | 130.37 | 55.28 | 17.49 |
| sjf | 990.86 | 53.58 | 30.24 | 36.84 |
| rr | 263.07 | 42.24 | 36.98 | 16.15 |
| drr | 287.56 | 39.12 | 30.68 | 16.18 |

## RR vs DRR (A29)

| class | rr forfeited | drr forfeited |
|---|---|---|
| small | 0 | 0 |
| medium | 27830 | 0 |
| large | 130327 | 0 |
| longline | 0 | 0 |

A14 fired: rr = 1100, drr = 0
