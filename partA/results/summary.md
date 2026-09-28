# Part A experiment summary

Q = 8192 bytes, N = 2000 requests/run, 20 seed files excluded.

## Per-run (A28)

| run | server_threads | waiting p50 (ms) | waiting p99 (ms) | throughput (req/s) | A14 fired |
|---|---|---|---|---|---|
| fcfs | 4 | 0.1032 | 1.4334 | 10602 | 0 |
| sjf | 4 | 0.0722 | 2.6565 | 10608 | 0 |
| rr | 4 | 0.0409 | 0.1605 | 9650 | 826 |
| drr | 4 | 0.0418 | 0.1624 | 9263 | 0 |
| fcfs_st1 | 1 | 0.9510 | 4.7401 | 4601 | 0 |
| rr_st1 | 1 | 0.2298 | 0.5672 | 3974 | 744 |

## Normalised slowdown, median ns/byte (A21, reference config)

| policy | small | medium | large | longline |
|---|---|---|---|---|
| fcfs | 151.15 | 13.09 | 6.61 | 1.58 |
| sjf | 106.98 | 13.56 | 8.41 | 5.23 |
| rr | 91.97 | 15.48 | 15.97 | 4.89 |
| drr | 99.27 | 15.85 | 15.91 | 6.08 |

## Normalised slowdown, p99 ns/byte (A21, reference config)

| policy | small | medium | large | longline |
|---|---|---|---|---|
| fcfs | 1498.66 | 65.64 | 30.16 | 11.99 |
| sjf | 957.83 | 61.27 | 38.99 | 44.43 |
| rr | 243.24 | 42.93 | 35.68 | 14.95 |
| drr | 258.79 | 45.59 | 37.61 | 17.60 |

## RR vs DRR (A29)

| class | rr forfeited | drr forfeited |
|---|---|---|
| small | 0 | 0 |
| medium | 27739 | 0 |
| large | 115924 | 0 |
| longline | 0 | 0 |

A14 fired: rr = 826, drr = 0
